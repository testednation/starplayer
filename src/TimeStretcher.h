#pragma once
// TimeStretcher.h  –  Playback speed DSP shared by the WASAPI and DirectSound
// renderers. Two modes:
//   1. WSOLA time-stretch (pitch preserved)  – synchronized overlap-add with
//      cross-correlation seek, the classic algorithm used by players.
//   2. Linear-interpolation rate convert (pitch shifts, "tape" mode).
// Header-only so both renderer backends compile it in place.
#include <cmath>
#include <vector>
#include <cstdint>

class CTimeStretcher {
public:
    CTimeStretcher() : m_readPos(0.0), m_rrPos(0.0), m_firstSeg(true) {}

    void Reset() {
        m_fifo.clear();
        m_out.clear();
        m_tail.clear();
        m_rrFifo.clear();
        m_readPos = 0.0;
        m_rrPos = 0.0;
        m_firstSeg = true;
    }

    // Feed interleaved input frames at the device sample rate; appends
    // speed-adjusted frames to the internal output FIFO.
    void Feed(const float* in, int inFrames, int channels, int sampleRate,
              float speed, bool pitchPreserve)
    {
        if (inFrames <= 0 || channels <= 0) return;
        if (speed <= 0.0f) speed = 1.0f;

        if (!pitchPreserve) {
            // Rate mode consumes its own FIFO, so feed through it.
            m_rrFifo.insert(m_rrFifo.end(), in, in + (size_t)inFrames * channels);
            RunRateConvert(channels, speed, m_out);
            return;
        }
        StretchFeed(in, inFrames, channels, sampleRate, speed);
    }

    // Copy up to maxFrames out of the internal output FIFO. Returns copied frames.
    int Drain(float* dst, int maxFrames, int channels) {
        if (channels <= 0 || maxFrames <= 0) return 0;
        size_t want = (size_t)maxFrames * channels;
        size_t take = want < m_out.size() ? want : m_out.size();
        int frames = (int)(take / channels);
        take = (size_t)frames * channels;
        if (take > 0) {
            memcpy(dst, m_out.data(), take * sizeof(float));
            m_out.erase(m_out.begin(), m_out.begin() + (long)take);
        }
        return frames;
    }

    int PendingFrames(int channels) const {
        return channels > 0 ? (int)(m_out.size() / channels) : 0;
    }

    bool HasPendingInput() const { return !m_fifo.empty() || !m_rrFifo.empty(); }

private:
    // ---------------- WSOLA (pitch preserved) ----------------
    void StretchFeed(const float* in, int inFrames, int channels, int sampleRate, float speed) {
        m_fifo.insert(m_fifo.end(), in, in + (size_t)inFrames * channels);

        int N = (int)((int64_t)sampleRate * 42 / 1000);   // ~42 ms analysis window
        if (N < 512) N = 512;
        if ((N & 1)) N++;
        int H = N / 2;                                    // synthesis hop
        int K = sampleRate / 128;                         // ±7.8 ms correlation seek
        if (K < 64) K = 64;

        if ((int)m_window.size() != N) {
            m_window.resize(N);
            for (int i = 0; i < N; i++)
                m_window[i] = 0.5f - 0.5f * cosf(2.0f * 3.1415926535f * i / (float)N); // periodic Hann: w[i]+w[i+H]==1
            m_tail.assign((size_t)H * channels, 0.0f);
        }

        const size_t ch = (size_t)channels;
        const int64_t F = (int64_t)(m_fifo.size() / ch);

        while (true) {
            int64_t base = (int64_t)m_readPos;
            if (base + K + N > F) break;                  // need room for offset search

            int64_t off = 0;
            if (!m_firstSeg) {
                // Normalized-ish cross-correlation on channel 0 (stride 2 for CPU)
                // Clamp the lower bound so base+o never indexes before the FIFO
                int64_t oMin = (base >= K) ? -K : -base;
                double best = -1e300;
                for (int64_t o = oMin; o <= K; o++) {
                    const float* a = &m_fifo[(size_t)((base + o)) * ch];
                    const float* b = m_tail.data();
                    double sum = 0.0;
                    for (int i = 0; i < H; i += 2)
                        sum += (double)a[(size_t)i * ch] * b[(size_t)i * ch];
                    if (sum > best) { best = sum; off = o; }
                }
            }

            int64_t s = base + off;                       // segment start (frames)
            const float* seg = &m_fifo[(size_t)s * ch];

            if (m_firstSeg) {
                m_out.resize((size_t)N * ch);
                for (int i = 0; i < N; i++)
                    for (size_t c = 0; c < ch; c++)
                        m_out[(size_t)i * ch + c] = seg[(size_t)i * ch + c] * m_window[i];
                for (int j = 0; j < H; j++)
                    for (size_t c = 0; c < ch; c++)
                        m_tail[(size_t)j * ch + c] = seg[(size_t)(H + j) * ch + c] * m_window[H + j];
                m_firstSeg = false;
            } else {
                // Output step = H frames: blend previous tail + windowed first half
                size_t oldSize = m_out.size();
                m_out.resize(oldSize + (size_t)H * ch);
                for (int i = 0; i < H; i++) {
                    for (size_t c = 0; c < ch; c++) {
                        m_out[oldSize + (size_t)i * ch + c] =
                            m_tail[(size_t)i * ch + c] + seg[(size_t)i * ch + c] * m_window[i];
                    }
                }
                for (int j = 0; j < H; j++) {
                    for (size_t c = 0; c < ch; c++) {
                        m_tail[(size_t)j * ch + c] = seg[(size_t)(H + j) * ch + c] * m_window[H + j];
                    }
                }
            }

            m_readPos += (double)H * speed;

            // Trim consumed input (keep K frames of look-back)
            if (m_readPos > (double)(4 * N)) {
                int64_t trim = (int64_t)m_readPos - K;
                if (trim > 0) {
                    size_t trimElems = (size_t)trim * ch;
                    if (trimElems <= m_fifo.size()) {
                        m_fifo.erase(m_fifo.begin(), m_fifo.begin() + (long)trimElems);
                        m_readPos -= (double)trim;
                    }
                }
            }
        }
    }

    // ---------------- Linear rate convert (pitch shifts) ----------------
    void RunRateConvert(int channels, float speed, std::vector<float>& out) {
        const size_t ch = (size_t)channels;
        const int64_t F = (int64_t)(m_rrFifo.size() / ch);
        while (m_rrPos + 1.0 < (double)F) {
            int64_t i0 = (int64_t)m_rrPos;
            float frac = (float)(m_rrPos - (double)i0);
            const float* a = &m_rrFifo[(size_t)i0 * ch];
            const float* b = a + ch;
            for (size_t c = 0; c < ch; c++)
                out.push_back(a[c] + (b[c] - a[c]) * frac);
            m_rrPos += (double)speed;
        }
        // Trim consumed frames
        if (m_rrPos > 16384.0) {
            int64_t trim = (int64_t)m_rrPos;
            m_rrFifo.erase(m_rrFifo.begin(), m_rrFifo.begin() + (long)((size_t)trim * ch));
            m_rrPos -= (double)trim;
        }
    }

    std::vector<float> m_fifo;    // WSOLA input FIFO (interleaved)
    std::vector<float> m_out;     // pending output (interleaved)
    std::vector<float> m_tail;    // WSOLA overlap tail (H frames)
    std::vector<float> m_window;  // Hann window
    std::vector<float> m_rrFifo;  // rate-convert input FIFO
    double m_readPos;             // WSOLA read cursor (frames, incl. speed scaling)
    double m_rrPos;               // rate-convert cursor (frames)
    bool m_firstSeg;
};
