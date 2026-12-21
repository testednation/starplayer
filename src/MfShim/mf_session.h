#pragma once
// ============================================================================
// StarPlayer app-local MF shim -- media session / topology / clock (mf.dll)
// ============================================================================
// Implements the MF pipeline objects the shim previously stubbed with
// E_NOTIMPL: IMFMediaSession, IMFTopology, IMFTopologyNode, IMFTopoLoader,
// IMFPresentationClock (+ system time source) and rate control, plus the
// topology-completion logic that turns a partial topology
// (source stream node -> renderer output node) into a full topology by
// inserting a decoder MFT (StarPlayer's generic decoder from
// StarPlayerShellExt.dll when it is present beside the shim, otherwise an
// internal FFmpeg decoder MFT in mf_session.cpp with the same type
// negotiation).
//
// v3.1.0 slice A adds: tee nodes (one decoded stream fanned out to
// several output branches, e.g. EVR + an archive media sink, with
// partial-topology completion inserting one shared decoder before the
// tee), the sequencer source (MFCreateSequencerSource: playlist segments
// queued on the session, gapless-ish transitions on a continuous
// presentation clock), and scrubbing (rate 0 + Start seeks presenting
// single frames, thinning at high forward rates, and best-effort reverse
// by seek-back frame stepping through a decoded-frame cache -- not true
// reverse decode; see README-MF-SHIM.md for the exact policies).
//
// Renderers live in mf_evr.{h,cpp} (EVR video + SAR audio), capture in
// mf_capture.{h,cpp}. Only mf.dll links these three extra translation
// units; mfplat.dll / mfreadwrite.dll are unchanged. mf.dll additionally
// links d3d11/dxgi/user32/gdi32 (EVR present + screen capture) -- see
// README-MF-SHIM.md. No DRM/PlayReady: protected content is not supported
// and never claimed to be.
// ============================================================================
#include "mfshim_common.h"

#ifdef __MINGW32__
// mingw-w64's mfidl.h forward-declares IMFSequencerSource but never
// defines it (or the topology/presentation provider interfaces), so the
// shim declares them here with their real IIDs and vtable layouts
// (MSVC's mfidl.h already defines all three; do not redefine there).
// IID_IMFSequencerSource {197CD219-19CB-4DE1-A64C-ACF2EDCBE59E}
struct IMFSequencerSource : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE AppendTopology(
        IMFTopology* pTopology, DWORD dwFlags,
        MFSequencerElementId* pdwId) = 0;
    virtual HRESULT STDMETHODCALLTYPE DeleteTopology(
        MFSequencerElementId dwId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPresentationContext(
        IMFPresentationDescriptor* pPD, MFSequencerElementId* pdwId,
        IMFTopology** ppTopology) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateTopology(
        MFSequencerElementId dwId, IMFTopology* pTopology) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateTopologyFlags(
        MFSequencerElementId dwId, DWORD dwFlags) = 0;
};
// IID_IMFMediaSourceTopologyProvider {0E1D6009-C9F3-442D-8C51-A42D2D49452F}
struct IMFMediaSourceTopologyProvider : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMediaSourceTopology(
        IMFPresentationDescriptor* pPresentationDescriptor,
        IMFTopology** ppTopology) = 0;
};
// IID_IMFMediaSourcePresentationProvider {0E1D600A-C9F3-442D-8C51-A42D2D49452F}
struct IMFMediaSourcePresentationProvider : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetPresentationClock(
        IMFPresentationClock* pPresentationClock) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyPresentationEnd(
        IMFPresentationDescriptor* pPresentationDescriptor) = 0;
};
#endif // __MINGW32__

namespace shim {

// Private stats interface implemented by the shim EVR/SAR sinks so tests
// (and diagnostics) can count presented frames / rendered samples without
// a window. IID family xx=0x11 (0x10 is IShimDemuxAccess).
// {9B4E2A11-7C3F-4D88-A612-3E91F0B4C811}
struct IStarShimRendererStats : IUnknown {
    virtual UINT64 STDMETHODCALLTYPE GetPresentedCount() = 0; // frames/samples presented
    virtual UINT64 STDMETHODCALLTYPE GetDroppedCount() = 0;   // late frames dropped
    virtual BOOL STDMETHODCALLTYPE IsNullRenderer() = 0;      // headless/null device
};
extern const IID IID_IStarShimRendererStats;

// Stats v2: additionally the presentation time of the last presented
// frame/sample (100 ns), so scrub/seek tests can verify timestamp jumps.
// IID family xx=0x12. {9B4E2A11-7C3F-4D88-A612-3E91F0B4C812}
struct IStarShimRendererStats2 : IStarShimRendererStats {
    virtual LONGLONG STDMETHODCALLTYPE GetLastPresentedTime() = 0;
};
extern const IID IID_IStarShimRendererStats2;

extern const IID IID_IStarSequencerSource;
extern const IID IID_IStarMediaSourceTopologyProvider;
extern const IID IID_IStarMediaSourcePresentationProvider;

// ---- Factories used by mf_shim.cpp exports --------------------------------
HRESULT CreateMediaSession(IMFAttributes* configuration, IMFMediaSession** ppSession);
HRESULT CreateSequencerSource(IUnknown* reserved, IMFSequencerSource** ppSequencer);
HRESULT CreateTopology(IMFTopology** ppTopology);
HRESULT CreateTopologyNode(MF_TOPOLOGY_TYPE nodeType, IMFTopologyNode** ppNode);
HRESULT CreateTopoLoader(IMFTopoLoader** ppLoader);
HRESULT CreatePresentationClock(IMFPresentationClock** ppClock);
HRESULT CreateSystemTimeSource(IMFPresentationTimeSource** ppSource);
HRESULT GetService(IUnknown* object, REFGUID service, REFIID riid, void** ppv);
HRESULT GetTopoNodeCurrentType(IMFTopologyNode* node, DWORD streamIndex,
                               BOOL output, IMFMediaType** ppType);

// Internal FFmpeg decoder MFT (fallback when StarPlayerShellExt.dll's
// generic decoder cannot be activated). Input: any compressed subtype
// CodecIdForSubtype knows; output NV12/RGB32 video or PCM/Float audio.
HRESULT CreateInternalDecoderMft(bool video, IMFTransform** ppTransform);

// Monotonic system time in 100 ns units (QPC based).
MFTIME SystemTime100ns();

} // namespace shim
