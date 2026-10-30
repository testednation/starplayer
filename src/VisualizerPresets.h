#pragma once
// VisualizerPresets.h  –  MilkDrop-style fullscreen visualization engine
// GDI renderer with persistent trail fading (AlphaBlend) and 5 presets
// driven by the 16-band spectrum + mono waveform from the audio renderer.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

class CFullscreenVisualizer {
public:
    CFullscreenVisualizer();
    ~CFullscreenVisualizer();

    void NextPreset();
    int GetPreset() const { return m_preset; }
    const wchar_t* GetPresetName() const;

    static int PresetCount() { return 5; }

    // bands16: 0..1 energies; wave: mono waveform (-1..1); waveCount samples
    void Render(HDC hdcTarget, int w, int h,
                const float* bands16, const float* wave, int waveCount,
                bool isPlaying);

private:
    void EnsureSurface(HDC hdcRef, int w, int h);
    void FadeTrails(int w, int h, int alpha);
    float BassEnergy(const float* bands16);
    bool UpdateBeat(const float* bands16);

    // Preset painters
    void DrawSpectrumTunnel(HDC hdc, int w, int h, const float* bands, DWORD dt, bool beat);
    void DrawOscilloscope(HDC hdc, int w, int h, const float* wave, int waveCount, DWORD dt);
    void DrawParticleStorm(HDC hdc, int w, int h, const float* bands, DWORD dt, bool beat);
    void DrawMatrixRain(HDC hdc, int w, int h, const float* bands, DWORD dt, bool beat);
    void DrawPlasmaBars(HDC hdc, int w, int h, const float* bands, DWORD dt, bool beat);

    int  m_preset;
    HDC  m_hMemDC;
    HBITMAP m_hMemBmp;
    int  m_w, m_h;
    DWORD m_lastTick;

    // Beat detection
    float m_bassHistory[43];
    int   m_bassPos;
    DWORD m_lastBeatTick;
    float m_beatFlash;

    // Animation state
    float m_tunnelAngle;
    float m_waveDrift;

    // Particles (preset 2)
    struct Particle { float x, y, vx, vy, life, hue; };
    Particle m_particles[220];
    int m_particleCount;

    // Matrix rain heads (preset 3)
    float m_rainY[48];
    float m_rainSpeed[48];
};
