// StarPlayer app-local mf.dll replacement (subset). See README-MF-SHIM.md
// for the supported/unsupported list matching mf.def.
//
// Build: mf_shim.cpp + mfshim_common.cpp + mf_session.cpp + mf_evr.cpp +
// mf_capture.cpp (+ MftPerCodec.cpp like the other shim DLLs), FFmpeg +
// ole32/oleaut32/advapi32/shlwapi/ws2_32 + d3d11/dxgi/user32/gdi32.
// The media-session/topology pipeline, EVR/SAR renderers and capture are
// implemented in the mf_session/mf_evr/mf_capture translation units; DRM /
// PlayReady is not implemented and never claimed.
#include "mfshim_common.h"
#include "mf_session.h"
#include "mf_evr.h"
#include "mf_capture.h"

using namespace shim;

extern "C" {

STDAPI MFCreateSourceResolver(IMFSourceResolver** ppISourceResolver) {
    if (!ppISourceResolver) return E_POINTER;
    *ppISourceResolver = new CSourceResolver();
    return S_OK;
}
STDAPI MFCreatePresentationDescriptor(DWORD cStreamDescriptors,
                                      IMFStreamDescriptor** apStreamDescriptors,
                                      IMFPresentationDescriptor** ppPresentationDescriptor) {
    return CreatePresentationDescriptor(cStreamDescriptors, apStreamDescriptors,
                                        ppPresentationDescriptor);
}
STDAPI MFCreateStreamDescriptor(DWORD dwStreamIdentifier, DWORD cMediaTypes,
                                IMFMediaType** apMediaTypes,
                                IMFStreamDescriptor** ppDescriptor) {
    return CreateStreamDescriptor(dwStreamIdentifier, cMediaTypes, apMediaTypes,
                                  ppDescriptor);
}
STDAPI MFCreateSampleCopierMFT(IMFTransform** ppCopierMFT) {
    if (!ppCopierMFT) return E_POINTER;
    *ppCopierMFT = new CSampleCopierMft();
    return S_OK;
}
STDAPI MFShutdownObject(IUnknown* pUnk) {
    if (!pUnk) return E_POINTER;
    ComPtr<IMFShutdown> shutdown;
    if (SUCCEEDED(pUnk->QueryInterface(IID_IMFShutdown,
                                       (void**)shutdown.ReleaseAndGetAddressOf())))
        return shutdown->Shutdown();
    ComPtr<IMFMediaSink> sink;
    if (SUCCEEDED(pUnk->QueryInterface(IID_IMFMediaSink,
                                       (void**)sink.ReleaseAndGetAddressOf())))
        return sink->Shutdown();
    ComPtr<IMFMediaSource> source;
    if (SUCCEEDED(pUnk->QueryInterface(IID_IMFMediaSource,
                                       (void**)source.ReleaseAndGetAddressOf())))
        return source->Shutdown();
    return S_OK; // object has no shutdown interface; nothing to do
}

// ---- Media session / topology / clock (mf_session.cpp) --------------------
STDAPI MFCreateMediaSession(IMFAttributes* pConfiguration,
                            IMFMediaSession** ppMS) {
    return CreateMediaSession(pConfiguration, ppMS);
}
STDAPI MFCreateSequencerSource(IUnknown* pReserved,
                               IMFSequencerSource** ppSequencerSource) {
    return CreateSequencerSource(pReserved, ppSequencerSource);
}
STDAPI MFCreateTopology(IMFTopology** ppTopo) {
    return CreateTopology(ppTopo);
}
STDAPI MFCreateTopologyNode(MF_TOPOLOGY_TYPE NodeType,
                            IMFTopologyNode** ppNode) {
    return CreateTopologyNode(NodeType, ppNode);
}
STDAPI MFCreateTopoLoader(IMFTopoLoader** ppObj) {
    return CreateTopoLoader(ppObj);
}
STDAPI MFCreatePresentationClock(IMFPresentationClock** ppPresentationClock) {
    return CreatePresentationClock(ppPresentationClock);
}
STDAPI MFCreateSystemTimeSource(IMFPresentationTimeSource** ppSystemTimeSource) {
    return CreateSystemTimeSource(ppSystemTimeSource);
}
STDAPI MFGetService(IUnknown* punkObject, REFGUID guidService, REFIID riid,
                    LPVOID* ppvObject) {
    return GetService(punkObject, guidService, riid, ppvObject);
}
STDAPI MFGetTopoNodeCurrentType(IMFTopologyNode* pNode, DWORD dwStreamIndex,
                                BOOL fOutput, IMFMediaType** ppType) {
    return GetTopoNodeCurrentType(pNode, dwStreamIndex, fOutput, ppType);
}

// ---- Renderers (mf_evr.cpp) ------------------------------------------------
// MFCreateVideoRendererActivate with a null HWND selects the headless
// presenter (frames scheduled and counted, nothing drawn) -- a documented
// shim extension for tests/WinPE; stock MF requires a window.
STDAPI MFCreateVideoRendererActivate(HWND hwndVideo, IMFActivate** ppActivate) {
    return CreateVideoRendererActivate(hwndVideo, ppActivate);
}
STDAPI MFCreateAudioRendererActivate(IMFActivate** ppActivate) {
    return CreateAudioRendererActivate(ppActivate);
}
STDAPI MFCreateVideoRenderer(REFIID riidRenderer, void** ppVideoRenderer) {
    return CreateVideoRenderer(riidRenderer, ppVideoRenderer);
}
STDAPI MFCreateAudioRenderer(IMFAttributes* pAudioAttributes,
                             IMFMediaSink** ppSink) {
    return CreateAudioRenderer(pAudioAttributes, ppSink);
}

// ---- Capture (mf_capture.cpp) ----------------------------------------------
STDAPI MFEnumDeviceSources(IMFAttributes* pAttributes,
                           IMFActivate*** pppSourceActivate,
                           UINT32* pcSourceActivate) {
    return EnumDeviceSources(pAttributes, pppSourceActivate, pcSourceActivate);
}
STDAPI MFCreateDeviceSource(IMFAttributes* pAttributes,
                            IMFMediaSource** ppSource) {
    return CreateDeviceSource(pAttributes, ppSource);
}

} // extern "C"
