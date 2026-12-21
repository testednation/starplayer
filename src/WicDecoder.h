#pragma once
#include "Common.h"
#include <wincodec.h>

// ============================================================================
// StarPlayer Native Windows Imaging Component (WIC) FFmpeg Bitmap Decoder
// ============================================================================
// Exposes StarPlayer's FFmpeg image codecs (WebP, AVIF, HEIC/HEIF, JPEG XL,
// OpenEXR, QOI, PSD, DDS, HDR, PPM/PGM/PBM/PAM, TGA, JP2) to Windows Photos,
// Explorer, MS Paint, Office, .NET/WPF, and all WIC-aware Windows software.
// ============================================================================

class CStarWicFrameDecode : public IWICBitmapFrameDecode {
private:
    LONG m_cRef;
    UINT m_width;
    UINT m_height;
    std::vector<uint8_t> m_bgra; // top-down 32bpp BGRA (stride = m_width * 4)
    std::vector<std::pair<std::wstring,std::wstring>> m_metadata;
    // Per-frame tags (animation FrameDelay/Delay ms, LoopCount); merged
    // over m_metadata in GetMetadataQueryReader and preserved across
    // SetMetadata calls.
    std::vector<std::pair<std::wstring,std::wstring>> m_frameMetadata;
    std::vector<uint8_t> m_exif, m_xmp, m_icc;
    ComPtr<CStarWicFrameDecode> m_thumbnail;
public:
    void SetMetadata(std::vector<std::pair<std::wstring,std::wstring>> md,
                     std::vector<uint8_t> exif, std::vector<uint8_t> xmp, std::vector<uint8_t> icc);
    void SetFrameMetadata(std::vector<std::pair<std::wstring,std::wstring>> md) {
        m_frameMetadata = std::move(md);
    }
    void SetThumbnail(ComPtr<CStarWicFrameDecode> thumb);

public:
    CStarWicFrameDecode(UINT width, UINT height, std::vector<uint8_t>&& bgra);
    ~CStarWicFrameDecode();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IWICBitmapSource
    IFACEMETHODIMP GetSize(UINT* puiWidth, UINT* puiHeight) override;
    IFACEMETHODIMP GetPixelFormat(WICPixelFormatGUID* pPixelFormat) override;
    IFACEMETHODIMP GetResolution(double* pDpiX, double* pDpiY) override;
    IFACEMETHODIMP CopyPalette(IWICPalette* pIPalette) override;
    IFACEMETHODIMP CopyPixels(const WICRect* prc, UINT cbStride, UINT cbBufferSize, BYTE* pbBuffer) override;

    // IWICBitmapFrameDecode
    IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** ppIMetadataQueryReader) override;
    IFACEMETHODIMP GetColorContexts(UINT cCount, IWICColorContext** ppIColorContexts, UINT* pcActualCount) override;
    IFACEMETHODIMP GetThumbnail(IWICBitmapSource** ppIThumbnail) override;
};

class CStarWicDecoder : public IWICBitmapDecoder {
private:
    LONG m_cRef;
    std::mutex m_lock;
    std::vector<ComPtr<CStarWicFrameDecode>> m_frames;
    std::vector<std::pair<std::wstring,std::wstring>> m_metadata;
    std::vector<uint8_t> m_exif, m_xmp, m_icc;

    GUID m_containerFormat = GUID_ContainerFormatStarFFmpeg;
    bool DecodeMemoryBuffer(const std::vector<uint8_t>& data);
    bool DecodeSvgPdfEps(const std::vector<uint8_t>& data);
    static bool MatchesSupportedMagic(const uint8_t* hdr, size_t len);

public:
    CStarWicDecoder();
    void SetContainerFormatPreset(const GUID& g) { m_containerFormat = g; }
    ~CStarWicDecoder();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IWICBitmapDecoder
    IFACEMETHODIMP QueryCapability(IStream* pIStream, DWORD* pdwCapability) override;
    IFACEMETHODIMP Initialize(IStream* pIStream, WICDecodeOptions cacheOptions) override;
    IFACEMETHODIMP GetContainerFormat(GUID* pguidContainerFormat) override;
    IFACEMETHODIMP GetDecoderInfo(IWICBitmapDecoderInfo** ppIDecoderInfo) override;
    IFACEMETHODIMP CopyPalette(IWICPalette* pIPalette) override;
    IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** ppIMetadataQueryReader) override;
    IFACEMETHODIMP GetPreview(IWICBitmapSource** ppIBitmapSource) override;
    IFACEMETHODIMP GetColorContexts(UINT cCount, IWICColorContext** ppIColorContexts, UINT* pcActualCount) override;
    IFACEMETHODIMP GetThumbnail(IWICBitmapSource** ppIThumbnail) override;
    IFACEMETHODIMP GetFrameCount(UINT* pCount) override;
    IFACEMETHODIMP GetFrame(UINT index, IWICBitmapFrameDecode** ppIBitmapFrame) override;
};
