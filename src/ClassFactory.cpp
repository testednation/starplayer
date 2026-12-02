#include "ClassFactory.h"
#include "PreviewHandler.h"
#include "ThumbnailProvider.h"
#include "ShellContextMenu.h"
#include "WicDecoder.h"
#include "MftDecoder.h"
#include "ShellNamespace.h"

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
    else if (m_clsid == CLSID_StarPlayerWicDecoder) {
        CStarWicDecoder *pWic = new (std::nothrow) CStarWicDecoder();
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
    else if (m_clsid == CLSID_StarPlayerNamespace) {
        CStarShellNamespace *pNs = new (std::nothrow) CStarShellNamespace();
        if (!pNs) return E_OUTOFMEMORY;
        HRESULT hr = pNs->QueryInterface(riid, ppv);
        pNs->Release();
        return hr;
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
