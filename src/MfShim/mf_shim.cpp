// StarPlayer app-local mf.dll replacement (subset). See README-MF-SHIM.md
// for the supported/unsupported list matching mf.def.
//
// Build: mf_shim.cpp + mfshim_common.cpp, FFmpeg + ole32/kernel32 only.
// The media-session/topology pipeline is NOT implemented: those entry
// points are exported as honest E_NOTIMPL stubs so applications that import
// them still load and can fall back, instead of failing to start at all on
// a machine without Media Foundation.
#include "mfshim_common.h"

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
    return S_OK; // object has no shutdown interface; nothing to do
}

// ---- Honest E_NOTIMPL stubs (exported so importers load; see README) -------
STDAPI MFCreateMediaSession(IMFAttributes* /*pConfiguration*/,
                            IMFMediaSession** ppMS) {
    if (ppMS) *ppMS = nullptr;
    return E_NOTIMPL;
}
STDAPI MFCreateTopology(IMFTopology** ppTopo) {
    if (ppTopo) *ppTopo = nullptr;
    return E_NOTIMPL;
}
STDAPI MFCreateTopologyNode(MF_TOPOLOGY_TYPE /*NodeType*/,
                            IMFTopologyNode** ppNode) {
    if (ppNode) *ppNode = nullptr;
    return E_NOTIMPL;
}
STDAPI MFCreateTopoLoader(IMFTopoLoader** ppObj) {
    if (ppObj) *ppObj = nullptr;
    return E_NOTIMPL;
}

} // extern "C"
