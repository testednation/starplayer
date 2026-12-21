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
// Renderers live in mf_evr.{h,cpp} (EVR video + SAR audio), capture in
// mf_capture.{h,cpp}. Only mf.dll links these three extra translation
// units; mfplat.dll / mfreadwrite.dll are unchanged. mf.dll additionally
// links d3d11/dxgi/user32/gdi32 (EVR present + screen capture) -- see
// README-MF-SHIM.md. No DRM/PlayReady: protected content is not supported
// and never claimed to be.
// ============================================================================
#include "mfshim_common.h"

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

// ---- Factories used by mf_shim.cpp exports --------------------------------
HRESULT CreateMediaSession(IMFAttributes* configuration, IMFMediaSession** ppSession);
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
