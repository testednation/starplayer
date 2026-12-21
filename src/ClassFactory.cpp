#include "ClassFactory.h"
#include "PreviewHandler.h"
#include "ThumbnailProvider.h"
#include "ShellContextMenu.h"
#include "WicDecoder.h"
#include "MftDecoder.h"
#include "ShellNamespace.h"
#include "MfMediaSource.h"
#include "MftEncoder.h"
#include "WicEncoder.h"
#include "MftPerCodec.h"
#include "MftHardware.h"
#include "MfSink.h"

CClassFactory::CClassFactory(REFCLSID rclsid) : m_cRef(1), m_clsid(rclsid) {
    DllAddRef();
}

CClassFactory::~CClassFactory() {
    DllRelease();
}

IFACEMETHODIMP CClassFactory::QueryInterface(REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;

    if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory)) {
        *ppv = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CClassFactory::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG) CClassFactory::Release() {
    LONG cRef = InterlockedDecrement(&m_cRef);
    if (0 == cRef) {
        delete this;
    }
    return cRef;
}

IFACEMETHODIMP CClassFactory::CreateInstance(IUnknown *pUnkOuter, REFIID riid, void **ppv) {
    if (pUnkOuter != NULL) {
        return CLASS_E_NOAGGREGATION;
    }

    {
        HRESULT hrHw = StarCreateHardwareObject(m_clsid, riid, ppv);
        if (hrHw != S_FALSE) return hrHw;
        HRESULT hrSink = StarCreateSinkObject(m_clsid, riid, ppv);
        if (hrSink != S_FALSE) return hrSink;
    }
    if (m_clsid == CLSID_StarPlayerPreviewHandler || m_clsid == CLSID_WMPRichPreviewHandler) {
        CStarPlayerPreviewHandler *pHandler = new (std::nothrow) CStarPlayerPreviewHandler();
        if (!pHandler) return E_OUTOFMEMORY;
        HRESULT hr = pHandler->QueryInterface(riid, ppv);
        pHandler->Release();
        return hr;
    }
    else if (m_clsid == CLSID_StarPlayerThumbnailProvider) {
        CStarPlayerThumbnailProvider *pProvider = new (std::nothrow) CStarPlayerThumbnailProvider();
        if (!pProvider) return E_OUTOFMEMORY;
        HRESULT hr = pProvider->QueryInterface(riid, ppv);
        pProvider->Release();
        return hr;
    }
    else if (m_clsid == CLSID_StarPlayerContextMenu) {
        CStarPlayerContextMenu *pMenu = new (std::nothrow) CStarPlayerContextMenu();
        if (!pMenu) return E_OUTOFMEMORY;
        HRESULT hr = pMenu->QueryInterface(riid, ppv);
        pMenu->Release();
        return hr;
    }
    else if (m_clsid == CLSID_StarPlayerWicDecoder || m_clsid == CLSID_StarPlayerWicDecoderSvg ||
             m_clsid == CLSID_StarPlayerWicDecoderPdf || m_clsid == CLSID_StarPlayerWicDecoderEps) {
        CStarWicDecoder *pWic = new (std::nothrow) CStarWicDecoder();
        if (pWic && m_clsid == CLSID_StarPlayerWicDecoderSvg) pWic->SetContainerFormatPreset(GUID_ContainerFormatStarSvg);
        if (pWic && m_clsid == CLSID_StarPlayerWicDecoderPdf) pWic->SetContainerFormatPreset(GUID_ContainerFormatStarPdf);
        if (pWic && m_clsid == CLSID_StarPlayerWicDecoderEps) pWic->SetContainerFormatPreset(GUID_ContainerFormatStarEps);
        if (!pWic) return E_OUTOFMEMORY;
        HRESULT hr = pWic->QueryInterface(riid, ppv);
        pWic->Release();
        return hr;
    }
    else if (m_clsid == CLSID_StarPlayerMftVideoDecoder) {
        CStarMftVideoDecoder *pMftV = new (std::nothrow) CStarMftVideoDecoder();
        if (!pMftV) return E_OUTOFMEMORY;
        HRESULT hr = pMftV->QueryInterface(riid, ppv);
        pMftV->Release();
        return hr;
    }
    else if (m_clsid == CLSID_StarPlayerMftAudioDecoder) {
        CStarMftAudioDecoder *pMftA = new (std::nothrow) CStarMftAudioDecoder();
        if (!pMftA) return E_OUTOFMEMORY;
        HRESULT hr = pMftA->QueryInterface(riid, ppv);
        pMftA->Release();
        return hr;
    }
    else if (m_clsid == CLSID_StarPlayerByteStreamHandler) {
        auto* o = new (std::nothrow) CStarByteStreamHandler();
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->QueryInterface(riid, ppv); o->Release(); return hr;
    }
    else if (m_clsid == CLSID_StarPlayerSchemeHandler) {
        auto* o = new (std::nothrow) CStarSchemeHandler();
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->QueryInterface(riid, ppv); o->Release(); return hr;
    }
    else if (m_clsid == CLSID_StarPlayerMftVideoEncoder) {
        auto* o = new (std::nothrow) CStarMftVideoEncoder();
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->QueryInterface(riid, ppv); o->Release(); return hr;
    }
    else if (m_clsid == CLSID_StarPlayerMftAudioEncoder) {
        auto* o = new (std::nothrow) CStarMftAudioEncoder();
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->QueryInterface(riid, ppv); o->Release(); return hr;
    }
    else if (m_clsid == CLSID_StarPlayerMftVideoProcessor) {
        auto* o = new (std::nothrow) CStarMftVideoProcessor();
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->QueryInterface(riid, ppv); o->Release(); return hr;
    }
    else if (m_clsid == CLSID_StarPlayerWicEncoder ||
             m_clsid == CLSID_StarPlayerWicEncoderPng || m_clsid == CLSID_StarPlayerWicEncoderJpeg ||
             m_clsid == CLSID_StarPlayerWicEncoderBmp || m_clsid == CLSID_StarPlayerWicEncoderGif ||
             m_clsid == CLSID_StarPlayerWicEncoderTiff || m_clsid == CLSID_StarPlayerWicEncoderWebP ||
             m_clsid == CLSID_StarPlayerWicEncoderAvif || m_clsid == CLSID_StarPlayerWicEncoderHeic ||
             m_clsid == CLSID_StarPlayerWicEncoderJxl || m_clsid == CLSID_StarPlayerWicEncoderQoi ||
             m_clsid == CLSID_StarPlayerWicEncoderTga || m_clsid == CLSID_StarPlayerWicEncoderExr ||
             m_clsid == CLSID_StarPlayerWicEncoderDpx) {
        auto* o = new (std::nothrow) CStarWicEncoder();
        if (!o) return E_OUTOFMEMORY;
        // Per-container alias CLSIDs preset the format so WIC CreateEncoder(container) works.
        const char* fmt = nullptr;
        if (m_clsid == CLSID_StarPlayerWicEncoderPng) fmt = "png";
        else if (m_clsid == CLSID_StarPlayerWicEncoderJpeg) fmt = "jpeg";
        else if (m_clsid == CLSID_StarPlayerWicEncoderBmp) fmt = "bmp";
        else if (m_clsid == CLSID_StarPlayerWicEncoderGif) fmt = "gif";
        else if (m_clsid == CLSID_StarPlayerWicEncoderTiff) fmt = "tiff";
        else if (m_clsid == CLSID_StarPlayerWicEncoderWebP) fmt = "webp";
        else if (m_clsid == CLSID_StarPlayerWicEncoderAvif) fmt = "avif";
        else if (m_clsid == CLSID_StarPlayerWicEncoderHeic) fmt = "heic";
        else if (m_clsid == CLSID_StarPlayerWicEncoderJxl) fmt = "jxl";
        else if (m_clsid == CLSID_StarPlayerWicEncoderQoi) fmt = "qoi";
        else if (m_clsid == CLSID_StarPlayerWicEncoderTga) fmt = "tga";
        else if (m_clsid == CLSID_StarPlayerWicEncoderExr) fmt = "exr";
        else if (m_clsid == CLSID_StarPlayerWicEncoderDpx) fmt = "dpx";
        if (fmt) o->SetFormatByName(fmt);
        HRESULT hr = o->QueryInterface(riid, ppv); o->Release(); return hr;
    }
    else if (m_clsid == CLSID_StarPlayerNamespace) {
        CStarShellNamespace *pNs = new (std::nothrow) CStarShellNamespace();
        if (!pNs) return E_OUTOFMEMORY;
        HRESULT hr = pNs->QueryInterface(riid, ppv);
        pNs->Release();
        return hr;
    }

    else if (const StarMftFamily* fam = StarMftFamilyByClsid(m_clsid)) {
        StarMftSetPendingFamily(fam->key);
        IMFTransform* o = fam->video ? (IMFTransform*)new (std::nothrow) CStarMftVideoDecoder()
                                     : (IMFTransform*)new (std::nothrow) CStarMftAudioDecoder();
        StarMftSetPendingFamily(nullptr);
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->QueryInterface(riid, ppv); o->Release(); return hr;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP CClassFactory::LockServer(BOOL fLock) {
    if (fLock) {
        DllAddRef();
    } else {
        DllRelease();
    }
    return S_OK;
}
