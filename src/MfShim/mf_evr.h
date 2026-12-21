#pragma once
// StarPlayer app-local MF shim -- EVR video renderer + SAR audio renderer
// (mf.dll only). See mf_session.h / README-MF-SHIM.md.
//
// EVR: IMFMediaSink + one IMFStreamSink, IMFVideoRenderer,
// IMFVideoDisplayControl, IMFGetService (MR_VIDEO_RENDER_SERVICE),
// IMFClockStateSink. Presents NV12/RGB32 (also YV12/I420/YUY2 via swscale)
// to an HWND through a D3D11 swapchain with letterboxing; GDI StretchDIBits
// fallback when D3D11/shader compilation is unavailable. A null HWND (or
// STARPLAYER_SHIM_NULL_VIDEO=1) selects headless mode: frames are scheduled
// against the presentation clock and counted, nothing is drawn -- this is
// what the Wine smoke test uses. Late frames (>~2 frame durations behind
// the clock) are dropped and counted.
//
// SAR: IMFMediaSink + one IMFStreamSink, IMFSimpleAudioVolume,
// IMFAudioStreamVolume, IMFGetService (MR_POLICY_VOLUME_SERVICE /
// MR_STREAM_VOLUME_SERVICE), IMFClockStateSink. WASAPI shared-mode render
// with PCM autoconversion; when no endpoint is available (or
// STARPLAYER_SHIM_NULL_AUDIO=1) it renders to a null device paced by the
// presentation clock and counts samples.
#include "mf_session.h"
#include <evr.h>

namespace shim {

// EVR GUIDs are defined in mf_evr.cpp (the shim links no mfuuid and must not
// INITGUID evr.h, which would duplicate the mfidl GUIDs from
// mfshim_common.cpp).
extern const GUID kMrVideoRenderService; // MR_VIDEO_RENDER_SERVICE

HRESULT CreateVideoRendererActivate(HWND hwndVideo, IMFActivate** ppActivate);
HRESULT CreateAudioRendererActivate(IMFActivate** ppActivate);
HRESULT CreateVideoRenderer(REFIID riid, void** ppRenderer);
HRESULT CreateAudioRenderer(IMFAttributes* attributes, IMFMediaSink** ppSink);

} // namespace shim
