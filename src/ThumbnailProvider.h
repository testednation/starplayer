#pragma once
#include "Common.h"

class CStarPlayerThumbnailProvider : public IThumbnailProvider,
                                     public IInitializeWithFile,
                                     public IInitializeWithItem,
                                     public IInitializeWithStream {
private:
    LONG m_cRef;
    std::wstring m_filePath;

public:
    CStarPlayerThumbnailProvider();
    virtual ~CStarPlayerThumbnailProvider();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void **ppv);
    IFACEMETHODIMP_(ULONG) AddRef();
    IFACEMETHODIMP_(ULONG) Release();

    // IInitializeWithFile
    IFACEMETHODIMP Initialize(LPCWSTR pszFilePath, DWORD grfMode);

    // IInitializeWithItem
    IFACEMETHODIMP Initialize(IShellItem *psi, DWORD grfMode);

    // IInitializeWithStream
    IFACEMETHODIMP Initialize(IStream *pStream, DWORD grfMode);

    // IThumbnailProvider
    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP *phbmp, WTS_ALPHATYPE *pdwAlpha);
};
