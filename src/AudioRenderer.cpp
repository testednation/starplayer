#include "AudioRenderer.h"
#include <cmath>
#include <cstring>

static inline float SoftClipTanh(float x) {
    // Transparent linear pass-through up to +/-0.88, smooth soft-knee saturation above
    const float knee = 0.88f;
    const float headroom = 1.0f - knee; // 0.12f
    float ax = fabsf(x);
    if (ax <= knee) return x;
    float excess = (ax - knee) / headroom;
    // Fast rational tanh approximation accurate & monotonic
    float compressed = tanhf(excess);
    float out = knee + headroom * compressed;
    return (x >= 0.0f) ? out : -out;
}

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
      m_dolby3DMode(DOLBY_3D_OFF),
      m_dolbyRingPos(0),
      m_dolbyShadowLpL(0.0f), m_dolbyShadowLpR(0.0f),
      m_dolbyAirLpL(0.0f), m_dolbyAirLpR(0.0f),
      m_audioSmootherEnabled(true),
      m_eqPreset(EQ_FLAT), m_lastSampleRate(48000),
      m_speed(1.0f), m_pitchPreserve(true),
      m_ringCap(0), m_ringRead(0), m_ringWrite(0), m_ringCount(0),
      m_audioThreadRunning(false),
      m_prebufferReady(false), m_needFadeIn(true), m_wasUnderrun(false),
      m_smoothedVol(1.0f),
      m_audioClockSec(-1.0), m_totalFramesPushed(0), m_basePtsSec(-1.0),
      m_momentaryLufs(-70.0f), m_truePeakDb(-70.0f),
      m_wavePos(0) {
    for (int i = 0; i < 16; i++) m_spectrumBands[i] = 0.0f;
    for (int i = 0; i < WAVE_POINTS; i++) m_waveBuf[i] = 0.0f;
    for (int b = 0; b < 10; b++) m_customEqGains[b] = 0.0f;
    for (int c = 0; c < 8; c++) {
        m_declickPrev1[c] = 0.0f;
        m_declickPrev2[c] = 0.0f;
        m_declickEnv[c] = 0.02f;
        m_dcPrevIn[c] = 0.0f;
        m_dcPrevOut[c] = 0.0f;
        m_lastOutSample[c] = 0.0f;
    }
}

CAudioRenderer::~CAudioRenderer() {
    Cleanup();
}

void CAudioRenderer::ResetDSPStates() {
    for (auto& f : m_hissFilters) f.Reset();
    for (auto& f : m_humFilters) f.Reset();
    for (auto& f : m_voiceFilters) f.Reset();
    for (auto& f : m_crystalFilters) f.Reset();
    for (auto& f : m_dialogueFilters) f.Reset();
    for (auto& f : m_dolbyLfeFilters) f.Reset();
    for (auto& f : m_dolbyPinnaFilters) f.Reset();
    for (auto& chVec : m_eqFilters) {
        for (auto& f : chVec) f.Reset();
    }
    std::fill(m_surroundDelayRingL.begin(), m_surroundDelayRingL.end(), 0.0f);
    std::fill(m_surroundDelayRingR.begin(), m_surroundDelayRingR.end(), 0.0f);
    m_surroundDelayPos = 0;

    std::fill(m_dolbyRingL.begin(), m_dolbyRingL.end(), 0.0f);
    std::fill(m_dolbyRingR.begin(), m_dolbyRingR.end(), 0.0f);
    std::fill(m_dolbyRingS.begin(), m_dolbyRingS.end(), 0.0f);
    m_dolbyRingPos = 0;
    m_dolbyShadowLpL = 0.0f;
    m_dolbyShadowLpR = 0.0f;
    m_dolbyAirLpL = 0.0f;
    m_dolbyAirLpR = 0.0f;

    for (int c = 0; c < 8; c++) {
        m_declickPrev1[c] = 0.0f;
        m_declickPrev2[c] = 0.0f;
        m_declickEnv[c] = 0.02f;
        m_dcPrevIn[c] = 0.0f;
        m_dcPrevOut[c] = 0.0f;
        m_lastOutSample[c] = 0.0f;
    }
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

    // 100ms shared-mode WASAPI endpoint buffer: responsive yet resistant to OS jitter
    REFERENCE_TIME bufferDuration = 1000000;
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

    // Allocate 4-second zero-allocation circular sample ring buffer
    int sr = (m_mixFormat && m_mixFormat->nSamplesPerSec > 0) ? (int)m_mixFormat->nSamplesPerSec : 48000;
    int ch = (m_mixFormat && m_mixFormat->nChannels > 0) ? (int)m_mixFormat->nChannels : 2;
    {
        std::lock_guard<std::mutex> fLock(m_fifoLock);
        m_ringCap = (size_t)sr * (size_t)ch * 4;
        m_ringBuf.assign(m_ringCap, 0.0f);
        m_ringRead = 0;
        m_ringWrite = 0;
        m_ringCount = 0;
    }

    m_lastSampleRate = sr;
    UpdateEqualizerCoeffs(sr);
    UpdateDolby3DCoeffs(sr);
    m_smoothedVol = m_isMuted.load() ? 0.0f : m_volume.load();
    m_prebufferReady = false;
    m_needFadeIn = true;
    m_wasUnderrun = false;
    m_isInitialized = true;
    return true;
}

void CAudioRenderer::Play() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_audioClient && !m_isPlaying) {
        m_needFadeIn = true;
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
    bool wasPlaying = m_isPlaying.load();

    // WASAPI requires Stop() before Reset(), otherwise Reset() fails with AUDCLNT_E_NOT_STOPPED
    if (m_audioClient) {
        if (wasPlaying) {
            m_audioClient->Stop();
        }
        m_audioClient->Reset();
    }

    {
        std::lock_guard<std::mutex> fLock(m_fifoLock);
        m_ringRead = 0;
        m_ringWrite = 0;
        m_ringCount = 0;
    }

    ResetDSPStates();
    m_envGain = 1.0f;
    m_stretcher.Reset();
    m_basePtsSec = -1.0;
    m_totalFramesPushed = 0;
    m_audioClockSec = -1.0;
    m_prebufferReady = false;
    m_needFadeIn = true;
    m_wasUnderrun = false;

    if (m_audioClient && wasPlaying) {
        m_audioClient->Start();
    }
}

size_t CAudioRenderer::GetQueuedAudioDurationMs() const {
    if (!m_mixFormat || m_mixFormat->nSamplesPerSec == 0 || m_mixFormat->nChannels == 0) return 0;
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_fifoLock));
    return (m_ringCount * 1000) / ((size_t)m_mixFormat->nSamplesPerSec * (size_t)m_mixFormat->nChannels);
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
    double sumSq = 0.0;
    float maxPeak = 0.0f;
    for (int s = 0; s < writeFrames; s++) {
        float mono = 0.0f;
        for (int ch = 0; ch < outChannels; ch++) {
            float v = pSamples[s * outChannels + ch];
            mono += v;
            float av = fabsf(v);
            if (av > maxPeak) maxPeak = av;
            sumSq += (double)v * (double)v;
        }
        m_waveBuf[m_wavePos] = mono / (float)outChannels;
        m_wavePos = (m_wavePos + 1) % WAVE_POINTS;
    }
    int totalSamples = writeFrames * outChannels;
    if (totalSamples > 0) {
        double meanSq = sumSq / (double)totalSamples;
        float instLufs = (meanSq > 1e-10) ? (float)(-0.691 + 10.0 * log10(meanSq)) : -70.0f;
        float instPeak = (maxPeak > 1e-5f) ? (float)(20.0 * log10((double)maxPeak)) : -70.0f;
        float prevLufs = m_momentaryLufs.load();
        float prevPeak = m_truePeakDb.load();
        m_momentaryLufs = prevLufs * 0.80f + instLufs * 0.20f;
        m_truePeakDb = (instPeak > prevPeak) ? instPeak : (prevPeak * 0.90f + instPeak * 0.10f);
    }
}

void CAudioRenderer::AudioThreadProc() {
    timeBeginPeriod(1);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    int prebufferWaitCount = 0;

    while (m_audioThreadRunning.load()) {
        if (!m_isPlaying.load() || !m_isInitialized.load()) {
            prebufferWaitCount = 0;
            Sleep(4);
            continue;
        }

        // Wait briefly for a 35ms pre-buffer after Flush/start so we never pump initial silence bursts
        if (!m_prebufferReady.load()) {
            size_t queuedMs = GetQueuedAudioDurationMs();
            if (queuedMs < 35 && prebufferWaitCount < 18) {
                prebufferWaitCount++;
                Sleep(2);
                continue;
            }
            m_prebufferReady = true;
            prebufferWaitCount = 0;
        }

        bool didWork = false;
        {
            std::lock_guard<std::mutex> clientLock(m_audioLock);
            if (!m_isPlaying.load() || !m_isInitialized.load() || !m_renderClient || !m_audioClient) {
                // State changed while acquiring lock
            } else {
                UINT32 padding = 0;
                HRESULT hr = m_audioClient->GetCurrentPadding(&padding);
                if (SUCCEEDED(hr)) {
                    int outChannels = m_mixFormat ? (int)m_mixFormat->nChannels : 2;
                    int outSampleRate = m_mixFormat ? (int)m_mixFormat->nSamplesPerSec : 48000;
                    UINT32 framesAvailable = (m_bufferFrameCount > padding) ? (m_bufferFrameCount - padding) : 0;

                    // Keep writes in smooth, moderate chunks (<= 25ms) to minimize latency & avoid huge silence fills
                    UINT32 maxChunkFrames = (UINT32)(std::max)(256, outSampleRate / 40);
                    if (framesAvailable > maxChunkFrames) framesAvailable = maxChunkFrames;

                    size_t availFramesInRing = 0;
                    {
                        std::lock_guard<std::mutex> fLock(m_fifoLock);
                        availFramesInRing = (outChannels > 0) ? (m_ringCount / (size_t)outChannels) : 0;
                    }

                    // If we have enough padding in WASAPI (> 18ms) and ring is momentarily empty,
                    // wait 2ms for DecodeLoop instead of writing premature silence!
                    UINT32 minSafePadding = (UINT32)(outSampleRate * 18 / 1000);
                    if (framesAvailable > 0 && (availFramesInRing > 0 || padding < minSafePadding)) {
                        UINT32 framesToRequest = framesAvailable;
                        if (availFramesInRing > 0 && availFramesInRing < framesToRequest) {
                            framesToRequest = (UINT32)availFramesInRing;
                        }

                        BYTE* pBuffer = nullptr;
                        hr = m_renderClient->GetBuffer(framesToRequest, &pBuffer);
                        if (SUCCEEDED(hr) && pBuffer) {
                            float* pOut = (float*)pBuffer;
                            size_t samplesNeeded = (size_t)framesToRequest * (size_t)outChannels;
                            size_t samplesWritten = 0;

                            {
                                std::lock_guard<std::mutex> fLock(m_fifoLock);
                                size_t toCopy = (std::min)(samplesNeeded, m_ringCount);
                                if (toCopy > 0 && m_ringCap > 0) {
                                    size_t firstPart = (std::min)(toCopy, m_ringCap - m_ringRead);
                                    memcpy(pOut, m_ringBuf.data() + m_ringRead, firstPart * sizeof(float));
                                    if (toCopy > firstPart) {
                                        memcpy(pOut + firstPart, m_ringBuf.data(), (toCopy - firstPart) * sizeof(float));
                                    }
                                    m_ringRead = (m_ringRead + toCopy) % m_ringCap;
                                    m_ringCount -= toCopy;
                                    samplesWritten = toCopy;
                                }
                            }

                            size_t writtenFrames = (outChannels > 0) ? (samplesWritten / (size_t)outChannels) : 0;
                            int clampCh = (std::min)(8, outChannels);

                            // Smooth cosine fade-in after Flush/Play/Underrun recovery (eliminates clicks/pops)
                            if (writtenFrames > 0 && (m_needFadeIn.exchange(false) || m_wasUnderrun)) {
                                size_t fadeFrames = (std::min)(writtenFrames, (size_t)(outSampleRate * 8 / 1000)); // ~8ms
                                if (fadeFrames < 1) fadeFrames = 1;
                                for (size_t f = 0; f < fadeFrames; f++) {
                                    float t = (float)(f + 1) / (float)fadeFrames;
                                    float gain = 0.5f * (1.0f - cosf(3.1415926535f * t));
                                    for (int c = 0; c < outChannels; c++) {
                                        pOut[f * outChannels + c] *= gain;
                                    }
                                }
                                m_wasUnderrun = false;
                            }

                            // Track last valid sample for seamless underrun concealment
                            if (writtenFrames > 0) {
                                size_t lastFrameIdx = (writtenFrames - 1) * (size_t)outChannels;
                                for (int c = 0; c < clampCh; c++) {
                                    m_lastOutSample[c] = pOut[lastFrameIdx + c];
                                }
                            }

                            // Click-free underrun concealment: smooth decay tail instead of hard jump to 0.0f
                            if (writtenFrames < framesToRequest) {
                                m_wasUnderrun = true;
                                size_t missingFrames = framesToRequest - writtenFrames;
                                size_t decayFrames = (std::min)(missingFrames, (size_t)(outSampleRate * 5 / 1000)); // ~5ms
                                for (size_t f = 0; f < missingFrames; f++) {
                                    float decay = (f < decayFrames && decayFrames > 0)
                                        ? 0.5f * (1.0f + cosf(3.1415926535f * (float)(f + 1) / (float)decayFrames))
                                        : 0.0f;
                                    for (int c = 0; c < outChannels; c++) {
                                        float lastS = (c < clampCh) ? m_lastOutSample[c] : 0.0f;
                                        pOut[(writtenFrames + f) * outChannels + c] = lastS * decay;
                                    }
                                }
                                for (int c = 0; c < clampCh; c++) m_lastOutSample[c] = 0.0f;
                            }

                            // Smooth per-sample volume & mute ramping (eliminates zipper noise & mute clicks)
                            float targetVol = m_isMuted.load() ? 0.0f : m_volume.load();
                            float curVol = m_smoothedVol;
                            const float volCoeff = 0.005f;
                            for (size_t f = 0; f < framesToRequest; f++) {
                                curVol += (targetVol - curVol) * volCoeff;
                                for (int c = 0; c < outChannels; c++) {
                                    float v = pOut[f * outChannels + c] * curVol;
                                    if (v > 1.0f) v = 1.0f;
                                    else if (v < -1.0f) v = -1.0f;
                                    pOut[f * outChannels + c] = v;
                                }
                            }
                            m_smoothedVol = curVol;

                            UpdateVisualizerData(pOut, (int)framesToRequest, outChannels);
                            m_renderClient->ReleaseBuffer(framesToRequest, 0);

                            // Only count REAL audio frames toward master clock (never silence underrun frames!)
                            if (writtenFrames > 0) {
                                int64_t total = m_totalFramesPushed.fetch_add((int64_t)writtenFrames) + (int64_t)writtenFrames;
                                double base = m_basePtsSec.load();
                                float speed = m_speed.load();
                                if (speed <= 0.05f) speed = 1.0f;
                                if (base >= 0.0 && outSampleRate > 0) {
                                    int64_t playedFrames = (std::max)((int64_t)0, total - (int64_t)padding);
                                    m_audioClockSec = base + ((double)playedFrames / (double)outSampleRate) * speed;
                                }
                            }
                            didWork = true;
                        }
                    }
                }
            }
        }

        Sleep(didWork ? 1 : 2);
    }
    timeEndPeriod(1);
}

void CAudioRenderer::WriteAudioFrame(AVFrame* frame, SwrContext*& swrCtx) {
    if (!m_isInitialized || !frame) return;

    int outSampleRate = m_mixFormat->nSamplesPerSec;
    int outChannels = m_mixFormat->nChannels;
    if (outSampleRate <= 0 || outChannels <= 0) return;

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

    int totalFloats = srcFrames * outChannels;
    if ((int)m_dspBuf.size() < totalFloats) {
        m_dspBuf.resize((size_t)totalFloats);
    }
    memcpy(m_dspBuf.data(), pSrc, (size_t)totalFloats * sizeof(float));
    float* pSamples = m_dspBuf.data();

    // 0. Always-On NaN/Inf Sanitizer + Audio Artifact Smoother / De-Clicker + DC Blocker
    int clampCh = (std::min)(8, outChannels);
    bool smoothOn = m_audioSmootherEnabled.load();
    for (int s = 0; s < srcFrames; s++) {
        for (int ch = 0; ch < outChannels; ch++) {
            int idx = s * outChannels + ch;
            float x = pSamples[idx];
            if (!std::isfinite(x)) x = 0.0f;
            if (x > 4.0f) x = 4.0f;
            else if (x < -4.0f) x = -4.0f;

            if (ch < clampCh) {
                if (smoothOn) {
                    // Adaptive transient click / artifact impulse detector & smoother
                    float prev1 = m_declickPrev1[ch];
                    float prev2 = m_declickPrev2[ch];
                    float env = m_declickEnv[ch];
                    float delta = x - prev1;
                    float absDelta = fabsf(delta);
                    float maxAllowedStep = (std::max)(0.26f, env * 4.2f);

                    // If sample jumps violently beyond local signal envelope (digital pop / packet discontinuity),
                    // slew smoothly from linear prediction instead of letting the harsh click pass through.
                    if (absDelta > maxAllowedStep) {
                        float pred = prev1 + 0.5f * (prev1 - prev2);
                        float err = x - pred;
                        if (fabsf(err) > maxAllowedStep) {
                            x = prev1 + ((delta >= 0.0f) ? maxAllowedStep : -maxAllowedStep);
                        }
                    }

                    // Update envelope slowly so normal music dynamics pass untouched
                    m_declickEnv[ch] = env * 0.992f + fabsf(x) * 0.008f;
                    m_declickPrev2[ch] = prev1;
                    m_declickPrev1[ch] = x;
                }

                // Subtle DC-blocking high-pass filter (removes sub-5Hz DC thumps from bad edits/streams)
                float dcOut = x - m_dcPrevIn[ch] + 0.995f * m_dcPrevOut[ch];
                m_dcPrevIn[ch] = x;
                m_dcPrevOut[ch] = dcOut;
                x = dcOut;
            }
            pSamples[idx] = x;
        }
    }

    // 1. 10-Band Graphic Equalizer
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

    // 2. Noise Reduction (Hiss Low-Pass + 60Hz Hum Notch)
    if (m_noiseReductionEnabled.load()) {
        if ((int)m_hissFilters.size() < outChannels) {
            m_hissFilters.resize(outChannels);
            m_humFilters.resize(outChannels);
            float wHiss = 2.0f * 3.1415926535f * 9500.0f / (float)outSampleRate;
            float coswH = cosf(wHiss), alphaH = sinf(wHiss) / (2.0f * 0.707f);
            float b0H = (1.0f - coswH) / 2.0f, b1H = 1.0f - coswH, b2H = (1.0f - coswH) / 2.0f;
            float a0H = 1.0f + alphaH, a1H = -2.0f * coswH, a2H = 1.0f - alphaH;

            float wHum = 2.0f * 3.1415926535f * 60.0f / (float)outSampleRate;
            float coswN = cosf(wHum), alphaN = sinf(wHum) / (2.0f * 10.0f);
            float a0N = 1.0f + alphaN;
            for (int ch = 0; ch < outChannels; ch++) {
                m_hissFilters[ch].b0 = b0H / a0H; m_hissFilters[ch].b1 = b1H / a0H; m_hissFilters[ch].b2 = b2H / a0H;
                m_hissFilters[ch].a1 = a1H / a0H; m_hissFilters[ch].a2 = a2H / a0H;

                m_humFilters[ch].b0 = 1.0f / a0N; m_humFilters[ch].b1 = (-2.0f * coswN) / a0N; m_humFilters[ch].b2 = 1.0f / a0N;
                m_humFilters[ch].a1 = (-2.0f * coswN) / a0N; m_humFilters[ch].a2 = (1.0f - alphaN) / a0N;
            }
        }
        for (int ch = 0; ch < outChannels; ch++) {
            for (int s = 0; s < srcFrames; s++) {
                int idx = s * outChannels + ch;
                float v = m_humFilters[ch].Process(pSamples[idx]);
                pSamples[idx] = m_hissFilters[ch].Process(v);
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

    // 5. WinDVD / PowerDVD Dialogue Clarifier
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

    // 7. Dolby 3D Spatial Sound Engine (Virtual 7.1 Theater / Binaural Atmos / Concert Hall)
    Dolby3DMode d3d = (Dolby3DMode)m_dolby3DMode.load();
    if (d3d != DOLBY_3D_OFF && outChannels >= 2) {
        const int DOLBY_RING = 4096; // ~85ms @ 48kHz
        if ((int)m_dolbyRingL.size() != DOLBY_RING) {
            m_dolbyRingL.assign(DOLBY_RING, 0.0f);
            m_dolbyRingR.assign(DOLBY_RING, 0.0f);
            m_dolbyRingS.assign(DOLBY_RING, 0.0f);
            m_dolbyRingPos = 0;
        }
        if ((int)m_dolbyLfeFilters.size() < outChannels || (int)m_dolbyPinnaFilters.size() < outChannels) {
            UpdateDolby3DCoeffs(outSampleRate);
        }

        // Prime-spaced reflection taps scaled to sample rate
        float srScale = (float)outSampleRate / 48000.0f;
        int tapItd   = (std::max)(4, (int)(18.0f * srScale));    // ~0.38ms binaural ITD
        int tapSide1 = (std::max)(32, (int)(353.0f * srScale));  // ~7.3ms front/side wall
        int tapSide2 = (std::max)(64, (int)(659.0f * srScale));  // ~13.7ms side surround
        int tapElev  = (std::max)(80, (int)(863.0f * srScale));  // ~18.0ms ceiling / elevation
        int tapRear1 = (std::max)(100, (int)(1013.0f * srScale));// ~21.1ms rear surround L/R
        int tapRear2 = (std::max)(150, (int)(1511.0f * srScale));// ~31.5ms hall spatial tail
        int tapHall  = (std::max)(200, (int)(2111.0f * srScale));// ~44.0ms concert back wall

        // Clamp taps inside ring
        auto clampTap = [DOLBY_RING](int t) { return (std::min)(DOLBY_RING - 2, (std::max)(1, t)); };
        tapItd   = clampTap(tapItd);
        tapSide1 = clampTap(tapSide1);
        tapSide2 = clampTap(tapSide2);
        tapElev  = clampTap(tapElev);
        tapRear1 = clampTap(tapRear1);
        tapRear2 = clampTap(tapRear2);
        tapHall  = clampTap(tapHall);

        // Mode-tuned acoustic parameters
        float widthGain   = (d3d == DOLBY_3D_CONCERT) ? 1.48f : ((d3d == DOLBY_3D_CINEMA) ? 1.38f : 1.28f);
        float centerGain  = (d3d == DOLBY_3D_CINEMA)  ? 1.04f : 1.00f;
        float crossGain   = (d3d == DOLBY_3D_HEADPHONE) ? 0.24f : 0.14f;
        float earlyGain   = (d3d == DOLBY_3D_CONCERT) ? 0.22f : ((d3d == DOLBY_3D_CINEMA) ? 0.16f : 0.11f);
        float rearGain    = (d3d == DOLBY_3D_CONCERT) ? 0.20f : ((d3d == DOLBY_3D_CINEMA) ? 0.18f : 0.13f);
        float elevGain    = (d3d == DOLBY_3D_HEADPHONE) ? 0.11f : 0.08f;
        float outTrim     = (d3d == DOLBY_3D_CONCERT) ? 0.80f : 0.84f;

        for (int s = 0; s < srcFrames; s++) {
            int idxL = s * outChannels + 0;
            int idxR = s * outChannels + 1;

            // LFE bass warmth & pinna elevation shelf on stereo bus
            float inL = m_dolbyLfeFilters[0].Process(pSamples[idxL]);
            float inR = m_dolbyLfeFilters[1].Process(pSamples[idxR]);

            // Dolby Pro Logic II-style Mid/Side matrix decomposition
            float mid  = 0.5f * (inL + inR) * centerGain;
            float side = 0.5f * (inL - inR) * widthGain;

            float wideL = mid + side;
            float wideR = mid - side;

            int pos = m_dolbyRingPos;
            m_dolbyRingL[pos] = wideL;
            m_dolbyRingR[pos] = wideR;
            m_dolbyRingS[pos] = side;

            auto readRing = [DOLBY_RING](const std::vector<float>& ring, int p, int delay) -> float {
                return ring[(p - delay + DOLBY_RING) % DOLBY_RING];
            };

            // Binaural HRTF head-shadow crossfeed (1-pole LP @ ~3.8kHz on opposite ear)
            float rawCrossL = readRing(m_dolbyRingR, pos, tapItd);
            float rawCrossR = readRing(m_dolbyRingL, pos, tapItd);
            m_dolbyShadowLpL = m_dolbyShadowLpL * 0.65f + rawCrossL * 0.35f;
            m_dolbyShadowLpR = m_dolbyShadowLpR * 0.65f + rawCrossR * 0.35f;

            // Virtual 7.1 early reflections (front/side walls)
            float reflL = 0.55f * readRing(m_dolbyRingL, pos, tapSide1) + 0.45f * readRing(m_dolbyRingR, pos, tapSide2);
            float reflR = 0.55f * readRing(m_dolbyRingR, pos, tapSide1) + 0.45f * readRing(m_dolbyRingL, pos, tapSide2);

            // Decorrelated rear surround (opposite-polarity ambient side field for 360° envelopment)
            float rearS = 0.60f * readRing(m_dolbyRingS, pos, tapRear1) + 0.40f * readRing(m_dolbyRingS, pos, tapRear2);
            if (d3d == DOLBY_3D_CONCERT) {
                rearS += 0.35f * (readRing(m_dolbyRingL, pos, tapHall) - readRing(m_dolbyRingR, pos, tapHall)) * 0.5f;
            }

            // Overhead / Elevation spatial cue (warm high-air damped reflection)
            float rawAirL = readRing(m_dolbyRingL, pos, tapElev);
            float rawAirR = readRing(m_dolbyRingR, pos, tapElev);
            m_dolbyAirLpL = m_dolbyAirLpL * 0.45f + rawAirL * 0.55f;
            m_dolbyAirLpR = m_dolbyAirLpR * 0.45f + rawAirR * 0.55f;

            float outL = wideL
                       + m_dolbyShadowLpL * crossGain
                       + reflL * earlyGain
                       + rearS * rearGain
                       + m_dolbyAirLpL * elevGain;

            float outR = wideR
                       + m_dolbyShadowLpR * crossGain
                       + reflR * earlyGain
                       - rearS * rearGain
                       + m_dolbyAirLpR * elevGain;

            // Pinna elevation/clarity contour
            outL = m_dolbyPinnaFilters[0].Process(outL) * outTrim;
            outR = m_dolbyPinnaFilters[1].Process(outR) * outTrim;

            pSamples[idxL] = outL;
            pSamples[idxR] = outR;

            m_dolbyRingPos = (pos + 1) % DOLBY_RING;
        }
    }

    // 8. Volume Normalizer (Night Mode)
    if (m_normalizerEnabled.load()) {
        float peak = 0.0001f;
        for (int i = 0; i < totalFloats; i++) {
            float a = fabsf(pSamples[i]);
            if (a > peak) peak = a;
        }
        float targetGain = (std::max)(0.3f, (std::min)(3.5f, 0.6f / peak));
        m_envGain = m_envGain * 0.95f + targetGain * 0.05f;
        for (int i = 0; i < totalFloats; i++) {
            pSamples[i] *= m_envGain;
        }
    }

    // 9. Transparent Soft-Knee Limiter (prevents harsh digital clipping/crackling when stacking DSP effects)
    for (int i = 0; i < totalFloats; i++) {
        pSamples[i] = SoftClipTanh(pSamples[i]);
    }

    // Push into zero-allocation circular ring buffer (with brief backpressure if nearly full)
    size_t offset = 0;
    size_t remaining = (size_t)totalFloats;
    int waitRetries = 0;
    while (remaining > 0 && waitRetries < 40) {
        size_t pushed = 0;
        {
            std::lock_guard<std::mutex> lock(m_fifoLock);
            if (m_ringCap == 0) break;
            size_t freeSpace = m_ringCap - m_ringCount;
            pushed = (std::min)(remaining, freeSpace);
            if (pushed > 0) {
                size_t firstPart = (std::min)(pushed, m_ringCap - m_ringWrite);
                memcpy(m_ringBuf.data() + m_ringWrite, pSamples + offset, firstPart * sizeof(float));
                if (pushed > firstPart) {
                    memcpy(m_ringBuf.data(), pSamples + offset + firstPart, (pushed - firstPart) * sizeof(float));
                }
                m_ringWrite = (m_ringWrite + pushed) % m_ringCap;
                m_ringCount += pushed;
                offset += pushed;
                remaining -= pushed;
            }
        }
        if (remaining > 0) {
            if (!m_isPlaying.load() || !m_audioThreadRunning.load()) break;
            Sleep(3);
            waitRetries++;
        }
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
        m_ringBuf.clear();
        m_ringCap = 0;
        m_ringRead = 0;
        m_ringWrite = 0;
        m_ringCount = 0;
    }
}

void CAudioRenderer::UpdateDolby3DCoeffs(int sampleRate) {
    if (sampleRate <= 0) sampleRate = 48000;
    int channels = m_mixFormat ? (int)m_mixFormat->nChannels : 2;
    if (channels < 2) channels = 2;

    if ((int)m_dolbyLfeFilters.size() != channels) {
        m_dolbyLfeFilters.resize(channels);
        m_dolbyPinnaFilters.resize(channels);
    }

    Dolby3DMode mode = (Dolby3DMode)m_dolby3DMode.load();
    float lfeDb = (mode == DOLBY_3D_CINEMA) ? 3.5f : ((mode == DOLBY_3D_CONCERT) ? 2.5f : 2.0f);
    float airDb = (mode == DOLBY_3D_HEADPHONE) ? 2.5f : ((mode == DOLBY_3D_CINEMA) ? 2.0f : 1.5f);

    // 1. Low-shelf LFE warmth @ 85 Hz
    {
        float w0 = 2.0f * 3.1415926535f * 85.0f / (float)sampleRate;
        float cosw = cosf(w0);
        float A = powf(10.0f, lfeDb / 40.0f);
        float alpha = sinf(w0) / (2.0f * 0.707f);
        float sqA2 = 2.0f * sqrtf(A) * alpha;

        float b0 = A * ((A + 1.0f) - (A - 1.0f) * cosw + sqA2);
        float b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosw);
        float b2 = A * ((A + 1.0f) - (A - 1.0f) * cosw - sqA2);
        float a0 = (A + 1.0f) + (A - 1.0f) * cosw + sqA2;
        float a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * cosw);
        float a2 = (A + 1.0f) + (A - 1.0f) * cosw - sqA2;

        for (int ch = 0; ch < channels; ch++) {
            m_dolbyLfeFilters[ch].b0 = b0 / a0;
            m_dolbyLfeFilters[ch].b1 = b1 / a0;
            m_dolbyLfeFilters[ch].b2 = b2 / a0;
            m_dolbyLfeFilters[ch].a1 = a1 / a0;
            m_dolbyLfeFilters[ch].a2 = a2 / a0;
        }
    }

    // 2. High-shelf spatial pinna presence / elevation cue @ 7500 Hz
    {
        float w0 = 2.0f * 3.1415926535f * 7500.0f / (float)sampleRate;
        float cosw = cosf(w0);
        float A = powf(10.0f, airDb / 40.0f);
        float alpha = sinf(w0) / (2.0f * 0.707f);
        float sqA2 = 2.0f * sqrtf(A) * alpha;

        float b0 = A * ((A + 1.0f) + (A - 1.0f) * cosw + sqA2);
        float b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosw);
        float b2 = A * ((A + 1.0f) + (A - 1.0f) * cosw - sqA2);
        float a0 = (A + 1.0f) - (A - 1.0f) * cosw + sqA2;
        float a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cosw);
        float a2 = (A + 1.0f) - (A - 1.0f) * cosw - sqA2;

        for (int ch = 0; ch < channels; ch++) {
            m_dolbyPinnaFilters[ch].b0 = b0 / a0;
            m_dolbyPinnaFilters[ch].b1 = b1 / a0;
            m_dolbyPinnaFilters[ch].b2 = b2 / a0;
            m_dolbyPinnaFilters[ch].a1 = a1 / a0;
            m_dolbyPinnaFilters[ch].a2 = a2 / a0;
        }
    }
}

void CAudioRenderer::SetDolby3DMode(Dolby3DMode mode) {
    int m = (std::max)(0, (std::min)((int)DOLBY_3D_COUNT - 1, (int)mode));
    m_dolby3DMode = m;
    UpdateDolby3DCoeffs(m_lastSampleRate);
}

const wchar_t* CAudioRenderer::CycleDolby3DMode() {
    int next = (m_dolby3DMode.load() + 1) % (int)DOLBY_3D_COUNT;
    SetDolby3DMode((Dolby3DMode)next);
    return GetDolby3DModeName((Dolby3DMode)next);
}

const wchar_t* CAudioRenderer::GetDolby3DModeName(Dolby3DMode mode) {
    switch (mode) {
    case DOLBY_3D_CINEMA:    return L"Dolby 3D Cinema (Virtual 7.1 Theater)";
    case DOLBY_3D_HEADPHONE: return L"Dolby 3D Headphone (Binaural Atmos)";
    case DOLBY_3D_CONCERT:   return L"Dolby 3D Concert Hall (Wide Spatial)";
    default:                 return L"Off";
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
    for (int i = 0; i < n; i++) {
        out[i] = m_waveBuf[(m_wavePos + i) % WAVE_POINTS];
    }
}
