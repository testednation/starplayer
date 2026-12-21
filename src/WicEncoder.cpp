#include "WicEncoder.h"
#include <cstdio>
#include <cstring>
#include <cctype>
#include <map>
#include <unordered_map>
#include "WicMetadataEmbed.h"

// ============================================================================
// Encoder-options property bag (returned by CreateNewFrame)
// ============================================================================
namespace {

class CStarWicPropertyBag : public IPropertyBag2 {
private:
    LONG m_cRef;
    std::map<std::wstring, VARIANT> m_values;

public:
    CStarWicPropertyBag() : m_cRef(1) { DllAddRef(); }
    ~CStarWicPropertyBag() {
        for (auto& kv : m_values) VariantClear(&kv.second);
        DllRelease();
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IPropertyBag2)) {
            *ppv = static_cast<IPropertyBag2*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    IFACEMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_cRef);
        if (c == 0) delete this;
        return c;
    }

    IFACEMETHODIMP Read(ULONG cProperties, PROPBAG2* pPropBag, IErrorLog*,
                        VARIANT* pvarValue, HRESULT* phrError) override {
        if (!pPropBag || !pvarValue) return E_POINTER;
        bool allFound = true;
        for (ULONG i = 0; i < cProperties; i++) {
            VariantInit(&pvarValue[i]);
            HRESULT hr = WINCODEC_ERR_PROPERTYNOTFOUND;
            if (pPropBag[i].pstrName) {
                auto it = m_values.find(pPropBag[i].pstrName);
                if (it != m_values.end()) hr = VariantCopy(&pvarValue[i], &it->second);
            }
            if (FAILED(hr)) allFound = false;
            if (phrError) phrError[i] = hr;
        }
        return allFound ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP Write(ULONG cProperties, PROPBAG2* pPropBag,
                         VARIANT* pvarValue) override {
        if (!pPropBag || !pvarValue) return E_POINTER;
        for (ULONG i = 0; i < cProperties; i++) {
            if (!pPropBag[i].pstrName) return E_INVALIDARG;
            VARIANT copy;
            VariantInit(&copy);
            HRESULT hr = VariantCopy(&copy, &pvarValue[i]);
            if (FAILED(hr)) return hr;
            auto it = m_values.find(pPropBag[i].pstrName);
            if (it != m_values.end()) {
                VariantClear(&it->second);
                it->second = copy;
            } else {
                m_values.emplace(pPropBag[i].pstrName, copy);
            }
        }
        return S_OK;
    }

    IFACEMETHODIMP CountProperties(ULONG* pcProperties) override {
        if (!pcProperties) return E_POINTER;
        *pcProperties = (ULONG)m_values.size();
        return S_OK;
    }

    IFACEMETHODIMP GetPropertyInfo(ULONG iProperty, ULONG cProperties,
                                   PROPBAG2* pPropBag, ULONG* pcProperties) override {
        if (!pPropBag || !pcProperties) return E_POINTER;
        *pcProperties = 0;
        auto it = m_values.begin();
        for (ULONG i = 0; i < iProperty && it != m_values.end(); i++) ++it;
        while (*pcProperties < cProperties && it != m_values.end()) {
            PROPBAG2& out = pPropBag[*pcProperties];
            memset(&out, 0, sizeof(out));
            out.dwType = PROPBAG2_TYPE_DATA;
            out.vt = it->second.vt;
            size_t bytes = (it->first.size() + 1) * sizeof(wchar_t);
            out.pstrName = (LPOLESTR)CoTaskMemAlloc(bytes);
            if (!out.pstrName) return E_OUTOFMEMORY;
            memcpy(out.pstrName, it->first.c_str(), bytes);
            (*pcProperties)++;
            ++it;
        }
        return S_OK;
    }

    IFACEMETHODIMP LoadObject(LPCOLESTR, DWORD, IUnknown*, IErrorLog*) override {
        return E_NOTIMPL;
    }
};

bool VariantToFloat(const VARIANT& v, float* pOut) {
    switch (v.vt) {
        case VT_R4: *pOut = v.fltVal; return true;
        case VT_R8: *pOut = (float)v.dblVal; return true;
        case VT_I1: *pOut = (float)v.cVal; return true;
        case VT_I2: *pOut = (float)v.iVal; return true;
        case VT_I4: *pOut = (float)v.lVal; return true;
        case VT_UI1: *pOut = (float)v.bVal; return true;
        case VT_UI2: *pOut = (float)v.uiVal; return true;
        case VT_UI4: *pOut = (float)v.ulVal; return true;
        default: return false;
    }
}

bool VariantToBool(const VARIANT& v, bool* pOut) {
    if (v.vt == VT_BOOL) { *pOut = (v.boolVal != VARIANT_FALSE); return true; }
    float f;
    if (VariantToFloat(v, &f)) { *pOut = (f != 0.0f); return true; }
    return false;
}

UINT BytesPerPixelForFormat(const GUID& fmt) {
    if (fmt == GUID_WICPixelFormat32bppBGRA || fmt == GUID_WICPixelFormat32bppBGR)
        return 4;
    if (fmt == GUID_WICPixelFormat24bppBGR || fmt == GUID_WICPixelFormat24bppRGB)
        return 3;
    if (fmt == GUID_WICPixelFormat8bppGray)
        return 1;
    return 0;
}

} // namespace

// ============================================================================
// CStarWicFrameEncode
// ============================================================================
CStarWicFrameEncode::CStarWicFrameEncode() : m_cRef(1) {
    DllAddRef();
}

CStarWicFrameEncode::~CStarWicFrameEncode() {
    DllRelease();
}

IFACEMETHODIMP CStarWicFrameEncode::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IWICBitmapFrameEncode)) {
        *ppv = static_cast<IWICBitmapFrameEncode*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CStarWicFrameEncode::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG) CStarWicFrameEncode::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

HRESULT CStarWicFrameEncode::ReadOptionsBag() {
    if (!m_optionsBag) return S_OK;
    // 0=float quality, 1=bool, 2=float compression, 3=frame delay ms, 4=loop count
    struct Opt { const wchar_t* name; int kind; };
    static const Opt kOpts[] = {
        {L"ImageQuality", 0},
        {L"Lossless", 1},
        {L"CompressionQuality", 2},
        {L"FrameDelay", 3},
        {L"Delay", 3},
        {L"FrameDuration", 3},
        {L"Duration", 3},
        {L"LoopCount", 4},
        {L"AnimationLoopCount", 4},
    };
    for (const auto& opt : kOpts) {
        PROPBAG2 bag = {};
        bag.dwType = PROPBAG2_TYPE_DATA;
        bag.vt = VT_EMPTY;
        bag.pstrName = const_cast<LPOLESTR>(opt.name);
        VARIANT value;
        VariantInit(&value);
        HRESULT hrProp = E_FAIL;
        HRESULT hr = m_optionsBag->Read(1, &bag, nullptr, &value, &hrProp);
        if (SUCCEEDED(hr) && SUCCEEDED(hrProp)) {
            if (opt.kind == 1) {
                bool b;
                if (VariantToBool(value, &b)) {
                    m_options.lossless = b;
                    m_options.hasLossless = true;
                }
            } else if (opt.kind == 3 || opt.kind == 4) {
                float f;
                if (VariantToFloat(value, &f) && f >= 0.0f) {
                    int v = (int)lrintf(f);
                    if (opt.kind == 3) m_options.frameDelayMs = v;
                    else m_options.loopCount = v;
                }
            } else {
                float f;
                if (VariantToFloat(value, &f)) {
                    f = (std::max)(0.0f, (std::min)(1.0f, f));
                    if (opt.kind == 0) m_options.imageQuality = f;
                    else m_options.compressionQuality = f;
                }
            }
        }
        VariantClear(&value);
    }
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameEncode::Initialize(IPropertyBag2* pIEncoderOptions) {
    m_optionsBag = pIEncoderOptions; // may be null
    return ReadOptionsBag();
}

IFACEMETHODIMP CStarWicFrameEncode::SetSize(UINT uiWidth, UINT uiHeight) {
    if (uiWidth == 0 || uiHeight == 0) return E_INVALIDARG;
    if (m_linesWritten > 0 && (uiWidth != m_width || uiHeight != m_height))
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    // Sanity cap against absurd allocations (256 Mpx, like the decoder cap).
    if ((uint64_t)uiWidth * uiHeight > 256ull * 1024 * 1024)
        return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
    m_width = uiWidth;
    m_height = uiHeight;
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameEncode::SetResolution(double dpiX, double dpiY) {
    if (!(dpiX > 0.0) || !(dpiY > 0.0)) return E_INVALIDARG;
    m_dpiX = dpiX;
    m_dpiY = dpiY;
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameEncode::SetPixelFormat(WICPixelFormatGUID* pPixelFormat) {
    if (!pPixelFormat) return E_INVALIDARG;
    if (m_linesWritten > 0) {
        *pPixelFormat = m_pixelFormat;
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
    UINT bpp = BytesPerPixelForFormat(*pPixelFormat);
    if (bpp == 0) {
        // Unsupported request: substitute BGRA and report it back, per WIC
        // convention; the caller decides whether to convert or bail out.
        m_pixelFormat = GUID_WICPixelFormat32bppBGRA;
        m_bytesPerPixel = 4;
        *pPixelFormat = m_pixelFormat;
        return S_OK;
    }
    m_pixelFormat = *pPixelFormat;
    m_bytesPerPixel = bpp;
    *pPixelFormat = m_pixelFormat;
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameEncode::SetColorContexts(UINT cCount, IWICColorContext**) {
    // ICC embedding is not wired into the FFmpeg encoders yet.
    return (cCount == 0) ? S_OK : WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicFrameEncode::SetPalette(IWICPalette*) {
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicFrameEncode::SetThumbnail(IWICBitmapSource*) {
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicFrameEncode::WritePixels(UINT lineCount, UINT cbStride,
                                                UINT cbBufferSize, BYTE* pbPixels) {
    if (!pbPixels || lineCount == 0) return E_INVALIDARG;
    if (m_width == 0 || m_height == 0) return WINCODEC_ERR_NOTINITIALIZED;
    if (m_committed) return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    if (m_linesWritten + lineCount > m_height) return E_INVALIDARG;
    const UINT rowBytes = m_width * m_bytesPerPixel;
    if (cbStride < rowBytes) return E_INVALIDARG;
    if ((uint64_t)(lineCount - 1) * cbStride + rowBytes > cbBufferSize)
        return WINCODEC_ERR_INSUFFICIENTBUFFER;

    if (m_pixels.empty()) {
        try {
            m_pixels.assign((size_t)m_width * m_height * m_bytesPerPixel, 0);
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        }
    }
    for (UINT row = 0; row < lineCount; row++) {
        memcpy(m_pixels.data() + (size_t)(m_linesWritten + row) * rowBytes,
               pbPixels + (size_t)row * cbStride, rowBytes);
    }
    m_linesWritten += lineCount;
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameEncode::WriteSource(IWICBitmapSource* pIBitmapSource,
                                                WICRect* prc) {
    if (!pIBitmapSource) return E_INVALIDARG;
    if (m_committed || m_linesWritten > 0) return WINCODEC_ERR_UNSUPPORTEDOPERATION;

    UINT srcW = 0, srcH = 0;
    HRESULT hr = pIBitmapSource->GetSize(&srcW, &srcH);
    if (FAILED(hr)) return hr;
    WICRect rect = {0, 0, (INT)srcW, (INT)srcH};
    if (prc) rect = *prc;
    if (rect.X < 0 || rect.Y < 0 || rect.Width <= 0 || rect.Height <= 0 ||
        (UINT)(rect.X + rect.Width) > srcW || (UINT)(rect.Y + rect.Height) > srcH)
        return E_INVALIDARG;

    if (m_width == 0 && m_height == 0) {
        hr = SetSize((UINT)rect.Width, (UINT)rect.Height);
        if (FAILED(hr)) return hr;
    } else if (m_width != (UINT)rect.Width || m_height != (UINT)rect.Height) {
        return E_INVALIDARG;
    }

    // Convert through the WIC format converter unless the source already is
    // in exactly the frame's pixel format.
    GUID srcFormat = {};
    hr = pIBitmapSource->GetPixelFormat(&srcFormat);
    if (FAILED(hr)) return hr;

    ComPtr<IWICBitmapSource> source = pIBitmapSource;
    if (!(srcFormat == m_pixelFormat)) {
        ComPtr<IWICImagingFactory> factory;
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&factory));
        if (FAILED(hr)) return hr;
        ComPtr<IWICFormatConverter> converter;
        hr = factory->CreateFormatConverter(&converter);
        if (FAILED(hr)) return hr;
        hr = converter->Initialize(pIBitmapSource, m_pixelFormat,
                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom);
        if (FAILED(hr)) return hr;
        source = converter;
    }

    const UINT stride = m_width * m_bytesPerPixel;
    std::vector<uint8_t> buffer;
    try {
        buffer.assign((size_t)stride * m_height, 0);
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
    hr = source->CopyPixels(&rect, stride, (UINT)buffer.size(), buffer.data());
    if (FAILED(hr)) return hr;
    return WritePixels(m_height, stride, (UINT)buffer.size(), buffer.data());
}

IFACEMETHODIMP CStarWicFrameEncode::Commit() {
    if (m_committed) return S_OK;
    if (!IsComplete()) return WINCODEC_ERR_NOTINITIALIZED;
    ReadOptionsBag(); // pick up options written after Initialize()
    m_committed = true;
    return S_OK;
}


// v2.8.0 IWICMetadataQueryWriter: collects tags/blobs into StarMetadataBlobs,
// embedded at encoder Commit (JPEG/PNG/WebP/TIFF/GIF via StarEmbedMetadata,
// AVIF/HEIC/JXL tags via FFmpeg container metadata).
namespace {
class CStarWicMetadataWriter : public IWICMetadataQueryWriter {
    LONG m_cRef; StarMetadataBlobs* m_blobs; IUnknown* m_owner; GUID m_container;
public:
    CStarWicMetadataWriter(StarMetadataBlobs* b, IUnknown* owner, const GUID& c)
        : m_cRef(1), m_blobs(b), m_owner(owner), m_container(c) { DllAddRef(); if (m_owner) m_owner->AddRef(); }
    ~CStarWicMetadataWriter() { if (m_owner) m_owner->Release(); DllRelease(); }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER; *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IWICMetadataQueryWriter) || riid == __uuidof(IWICMetadataQueryReader)) {
            *ppv = static_cast<IWICMetadataQueryWriter*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    IFACEMETHODIMP_(ULONG) Release() override { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }
    IFACEMETHODIMP GetContainerFormat(GUID* g) override { if (!g) return E_INVALIDARG; *g = m_container; return S_OK; }
    IFACEMETHODIMP GetLocation(UINT cch, WCHAR* wz, UINT* actual) override {
        if (actual) *actual = 1; if (wz && cch) wz[0] = 0; return S_OK;
    }
    static std::string KeyName(LPCWSTR wz) {
        std::string k = WideToUtf8(wz ? wz : L"");
        while (!k.empty() && k[0] == '/') k.erase(k.begin());
        return k;
    }
    IFACEMETHODIMP GetMetadataByName(LPCWSTR wzName, PROPVARIANT* pvar) override {
        if (!wzName || !pvar) return E_INVALIDARG;
        PropVariantInit(pvar);
        std::string k = KeyName(wzName);
        auto it = m_blobs->tags.find(k);
        if (it != m_blobs->tags.end()) {
            std::wstring v = Utf8ToWide(it->second);
            pvar->vt = VT_LPWSTR;
            pvar->pwszVal = (LPWSTR)CoTaskMemAlloc((v.size() + 1) * sizeof(WCHAR));
            if (!pvar->pwszVal) return E_OUTOFMEMORY;
            wcscpy(pvar->pwszVal, v.c_str()); return S_OK;
        }
        const std::vector<uint8_t>* blob = nullptr;
        if (k == "exif" || k.find("exif") != std::string::npos) blob = &m_blobs->exif;
        else if (k == "xmp" || k.find("xmp") != std::string::npos) blob = &m_blobs->xmp;
        else if (k == "icc" || k.find("icc") != std::string::npos) blob = &m_blobs->icc;
        if (blob && !blob->empty()) {
            pvar->vt = VT_BLOB; pvar->blob.cbSize = (ULONG)blob->size();
            pvar->blob.pBlobData = (BYTE*)CoTaskMemAlloc(blob->size());
            if (!pvar->blob.pBlobData) return E_OUTOFMEMORY;
            memcpy(pvar->blob.pBlobData, blob->data(), blob->size()); return S_OK;
        }
        return WINCODEC_ERR_PROPERTYNOTFOUND;
    }
    IFACEMETHODIMP GetEnumerator(IEnumString** pp) override { if (pp) *pp = nullptr; return E_NOTIMPL; }
    IFACEMETHODIMP SetMetadataByName(LPCWSTR wzName, const PROPVARIANT* pvar) override {
        if (!wzName || !pvar) return E_INVALIDARG;
        std::string k = KeyName(wzName);
        // Normalise common WIC query paths to friendly tag names.
        if (k.find("271") != std::string::npos) k = "Make";
        else if (k.find("272") != std::string::npos) k = "Model";
        else if (k.find("315") != std::string::npos) k = "Artist";
        else if (k.find("33432") != std::string::npos) k = "Copyright";
        else if (k.find("270") != std::string::npos) k = "ImageDescription";
        else if (k.find("305") != std::string::npos) k = "Software";
        else if (k.find("36867") != std::string::npos || k.find("306") != std::string::npos) k = "DateTime";
        if (pvar->vt == VT_BLOB && pvar->blob.pBlobData) {
            std::vector<uint8_t> data(pvar->blob.pBlobData, pvar->blob.pBlobData + pvar->blob.cbSize);
            std::string lk = k; for (auto& c : lk) c = (char)tolower((unsigned char)c);
            if (lk.find("exif") != std::string::npos) m_blobs->exif = std::move(data);
            else if (lk.find("xmp") != std::string::npos) m_blobs->xmp = std::move(data);
            else if (lk.find("icc") != std::string::npos) m_blobs->icc = std::move(data);
            else return WINCODEC_ERR_UNSUPPORTEDOPERATION;
            return S_OK;
        }
        std::wstring v;
        if (pvar->vt == VT_LPWSTR && pvar->pwszVal) v = pvar->pwszVal;
        else if (pvar->vt == VT_BSTR && pvar->bstrVal) v = pvar->bstrVal;
        else if (pvar->vt == VT_UI2) v = std::to_wstring(pvar->uiVal);
        else if (pvar->vt == VT_UI4) v = std::to_wstring(pvar->ulVal);
        else if (pvar->vt == VT_I4) v = std::to_wstring(pvar->lVal);
        else return WINCODEC_ERR_UNSUPPORTEDOPERATION;
        m_blobs->tags[k] = WideToUtf8(v);
        return S_OK;
    }
    IFACEMETHODIMP RemoveMetadataByName(LPCWSTR wzName) override {
        if (!wzName) return E_INVALIDARG;
        m_blobs->tags.erase(KeyName(wzName)); return S_OK;
    }
};
} // namespace

IFACEMETHODIMP CStarWicFrameEncode::GetMetadataQueryWriter(
    IWICMetadataQueryWriter** ppIMetadataQueryWriter) {
    if (!ppIMetadataQueryWriter) return E_INVALIDARG;
    *ppIMetadataQueryWriter = new (std::nothrow) CStarWicMetadataWriter(&m_metadata, this, GUID_ContainerFormatStarFFmpeg);
    return *ppIMetadataQueryWriter ? S_OK : E_OUTOFMEMORY;
}

bool CStarWicFrameEncode::CopyBgra(std::vector<uint8_t>* pBgra) const {
    if (!pBgra || !IsComplete()) return false;
    const size_t pixels = (size_t)m_width * m_height;
    try {
        pBgra->assign(pixels * 4, 0);
    } catch (const std::bad_alloc&) {
        return false;
    }
    uint8_t* dst = pBgra->data();
    const uint8_t* src = m_pixels.data();
    if (m_pixelFormat == GUID_WICPixelFormat32bppBGRA) {
        memcpy(dst, src, pixels * 4);
    } else if (m_pixelFormat == GUID_WICPixelFormat32bppBGR) {
        for (size_t i = 0; i < pixels; i++) {
            dst[i * 4 + 0] = src[i * 4 + 0];
            dst[i * 4 + 1] = src[i * 4 + 1];
            dst[i * 4 + 2] = src[i * 4 + 2];
            dst[i * 4 + 3] = 0xFF;
        }
    } else if (m_pixelFormat == GUID_WICPixelFormat24bppBGR) {
        for (size_t i = 0; i < pixels; i++) {
            dst[i * 4 + 0] = src[i * 3 + 0];
            dst[i * 4 + 1] = src[i * 3 + 1];
            dst[i * 4 + 2] = src[i * 3 + 2];
            dst[i * 4 + 3] = 0xFF;
        }
    } else if (m_pixelFormat == GUID_WICPixelFormat24bppRGB) {
        for (size_t i = 0; i < pixels; i++) {
            dst[i * 4 + 0] = src[i * 3 + 2];
            dst[i * 4 + 1] = src[i * 3 + 1];
            dst[i * 4 + 2] = src[i * 3 + 0];
            dst[i * 4 + 3] = 0xFF;
        }
    } else if (m_pixelFormat == GUID_WICPixelFormat8bppGray) {
        for (size_t i = 0; i < pixels; i++) {
            dst[i * 4 + 0] = dst[i * 4 + 1] = dst[i * 4 + 2] = src[i];
            dst[i * 4 + 3] = 0xFF;
        }
    } else {
        return false;
    }
    return true;
}

// ============================================================================
// Format descriptors + runtime availability probe
// ============================================================================
namespace {

struct FormatDesc {
    StarWicFormatInfo info;
    const char* fallbackMuxer;      // single-frame only; may be nullptr
    const char* encoders[4];        // candidate encoder names, best first
    const char* multiEncoders[3];   // preferred when >1 frame (may be empty)
    AVCodecID codecId;
    bool allowCodecIdFallback;      // avcodec_find_encoder(codecId) if names miss
    bool hasAlpha;
};

const FormatDesc kFormats[] = {
    {{"png",  GUID_ContainerFormatPng,  "png",  "image2pipe", "png",      false},
     nullptr, {"png", nullptr}, {nullptr}, AV_CODEC_ID_PNG, true, true},
    {{"jpeg", GUID_ContainerFormatJpeg, "jpg",  "image2pipe", "mjpeg",    false},
     nullptr, {"mjpeg", nullptr}, {nullptr}, AV_CODEC_ID_MJPEG, true, false},
    {{"bmp",  GUID_ContainerFormatBmp,  "bmp",  "image2pipe", "bmp",      false},
     nullptr, {"bmp", nullptr}, {nullptr}, AV_CODEC_ID_BMP, true, true},
    {{"gif",  GUID_ContainerFormatGif,  "gif",  "gif",    "gif",      true},
     "image2pipe", {"gif", nullptr}, {"gif", nullptr}, AV_CODEC_ID_GIF, true, true},
    {{"tiff", GUID_ContainerFormatTiff, "tif",  "image2pipe", "tiff",     true},
     nullptr, {"tiff", nullptr}, {nullptr}, AV_CODEC_ID_TIFF, true, true},
    {{"webp", GUID_ContainerFormatStarWebP, "webp", "webp", "libwebp", true},
     "image2pipe", {"libwebp", "webp", nullptr}, {"libwebp_anim", "libwebp", nullptr},
     AV_CODEC_ID_WEBP, true, true},
    {{"avif", GUID_ContainerFormatStarAvif, "avif", "avif", "libaom-av1", true},
     nullptr, {"libaom-av1", "libsvtav1", "librav1e", nullptr},
     {"libaom-av1", "libsvtav1", "librav1e"}, AV_CODEC_ID_AV1, false, true},
    {{"heic", GUID_ContainerFormatStarHeic, "heic", "heif", "libx265", true},
     nullptr, {"libx265", nullptr}, {"libx265", nullptr},
     AV_CODEC_ID_HEVC, false, false},
    {{"jxl",  GUID_ContainerFormatStarJxl, "jxl", "image2pipe", "libjxl", true},
     nullptr, {"libjxl", nullptr}, {"libjxl_anim", nullptr},
     AV_CODEC_ID_JPEGXL, true, true},
    {{"qoi",  GUID_ContainerFormatStarQoi, "qoi", "image2pipe", "qoi",    false},
     nullptr, {"qoi", nullptr}, {nullptr}, AV_CODEC_ID_QOI, true, true},
    {{"tga",  GUID_ContainerFormatStarTga, "tga", "image2pipe", "tga",    false},
     nullptr, {"tga", nullptr}, {nullptr}, AV_CODEC_ID_TARGA, true, true},
    {{"exr",  GUID_ContainerFormatStarExr, "exr", "image2pipe", "exr",    false},
     nullptr, {"exr", nullptr}, {nullptr}, AV_CODEC_ID_EXR, true, true},
    {{"dpx",  GUID_ContainerFormatStarDpx, "dpx", "image2pipe", "dpx",    false},
     nullptr, {"dpx", nullptr}, {nullptr}, AV_CODEC_ID_DPX, true, false},
};
constexpr size_t kFormatCount = sizeof(kFormats) / sizeof(kFormats[0]);

const FormatDesc* FindDescByContainer(const GUID& container) {
    if (container == GUID_ContainerFormatStarFFmpeg) return &kFormats[0]; // png
    for (const auto& d : kFormats) {
        if (d.info.containerFormat == container) return &d;
    }
    return nullptr;
}

std::string LowerAscii(const char* s) {
    std::string out;
    if (s) {
        for (; *s; ++s) out.push_back((char)tolower((unsigned char)*s));
    }
    return out;
}

const FormatDesc* FindDescByName(const char* name) {
    std::string n = LowerAscii(name);
    if (n == "jpg" || n == "jfif") n = "jpeg";
    else if (n == "tif") n = "tiff";
    else if (n == "heif") n = "heic";
    else if (n == "jpegxl" || n == "jpeg-xl") n = "jxl";
    else if (n == "starffmpeg" || n == "star") n = "png";
    for (const auto& d : kFormats) {
        if (n == d.info.name) return &d;
    }
    return nullptr;
}

// First encoder that exists in the loaded FFmpeg build, or nullptr.
const AVCodec* FindEncoder(const FormatDesc& desc, bool multiFrame) {
    if (multiFrame) {
        for (const char* name : desc.multiEncoders) {
            if (name) {
                if (const AVCodec* c = avcodec_find_encoder_by_name(name)) return c;
            }
        }
    }
    for (const char* name : desc.encoders) {
        if (name) {
            if (const AVCodec* c = avcodec_find_encoder_by_name(name)) return c;
        }
    }
    if (desc.allowCodecIdFallback) return avcodec_find_encoder(desc.codecId);
    return nullptr;
}

const AVOutputFormat* FindMuxer(const FormatDesc& desc, bool multiFrame,
                                const AVCodec* codec) {
    std::string filename = std::string("starplayer.") + desc.info.extension;
    const AVOutputFormat* fmt = av_guess_format(desc.info.muxerName,
                                                filename.c_str(), nullptr);
    if (!fmt && !multiFrame && desc.fallbackMuxer) {
        fmt = av_guess_format(desc.fallbackMuxer, filename.c_str(), nullptr);
    }
    if (fmt && codec && avformat_query_codec(fmt, codec->id, FF_COMPLIANCE_NORMAL) == 0 &&
        strcmp(fmt->name, "image2pipe") != 0) {
        // image2 writes packets verbatim and under-reports codec support,
        // so it is exempt; every real container must claim the codec.
        return nullptr;
    }
    return fmt;
}

bool DescAvailable(const FormatDesc& desc) {
    const AVCodec* codec = FindEncoder(desc, false);
    return codec && FindMuxer(desc, false, codec) != nullptr;
}

// Seekable in-memory AVIO sink (heif/avif/gif muxers seek back to patch
// headers, so a plain append-only sink is not enough).
struct MemOut {
    std::vector<uint8_t> data;
    size_t pos = 0;
};

int MemOutWrite(void* opaque, const uint8_t* buf, int bufSize) {
    MemOut* io = reinterpret_cast<MemOut*>(opaque);
    if (!io || bufSize < 0) return AVERROR(EINVAL);
    size_t end = io->pos + (size_t)bufSize;
    try {
        if (end > io->data.size()) io->data.resize(end, 0);
    } catch (const std::bad_alloc&) {
        return AVERROR(ENOMEM);
    }
    memcpy(io->data.data() + io->pos, buf, (size_t)bufSize);
    io->pos = end;
    return bufSize;
}

int64_t MemOutSeek(void* opaque, int64_t offset, int whence) {
    MemOut* io = reinterpret_cast<MemOut*>(opaque);
    if (!io) return AVERROR(EINVAL);
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return (int64_t)io->data.size();
    int64_t newPos = 0;
    if (whence == SEEK_SET) newPos = offset;
    else if (whence == SEEK_CUR) newPos = (int64_t)io->pos + offset;
    else if (whence == SEEK_END) newPos = (int64_t)io->data.size() + offset;
    else return AVERROR(EINVAL);
    if (newPos < 0) return AVERROR(EINVAL);
    try {
        if ((size_t)newPos > io->data.size()) io->data.resize((size_t)newPos, 0);
    } catch (const std::bad_alloc&) {
        return AVERROR(ENOMEM);
    }
    io->pos = (size_t)newPos;
    return newPos;
}

void LogAvError(const char* what, int err) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof(buf));
    LogDebug(L"WicEncoder: %hs failed: %hs (%d)", what, buf, err);
    fprintf(stderr, "WicEncoder: %s failed: %s (%d)\n", what, buf, err);
}

void SetOptInt(AVCodecContext* ctx, const char* name, int64_t value) {
    if (ctx->priv_data) av_opt_set_int(ctx->priv_data, name, value, 0);
}
void SetOptStr(AVCodecContext* ctx, const char* name, const char* value) {
    if (ctx->priv_data) av_opt_set(ctx->priv_data, name, value, 0);
}
void SetOptDouble(AVCodecContext* ctx, const char* name, double value) {
    if (ctx->priv_data) av_opt_set_double(ctx->priv_data, name, value, 0);
}

// Quality/lossless mapping per encoder. Unknown options are ignored by
// av_opt_set, so one table can cover every candidate encoder of a format.
void ApplyOptions(AVCodecContext* ctx, const FormatDesc& desc,
                  const StarWicEncodeOptions& opt, bool multiFrame,
                  bool frameHasAlpha = false) {
    const std::string name = desc.info.name;
    const float quality = (opt.imageQuality >= 0.0f) ? opt.imageQuality
                          : (opt.compressionQuality >= 0.0f) ? opt.compressionQuality
                                                             : -1.0f;
    const bool lossless = opt.hasLossless && opt.lossless;

    if (name == "jpeg") {
        if (quality >= 0.0f) {
            int qscale = 31 - (int)lrintf(quality * 29.0f); // 1.0 -> 2, 0.0 -> 31
            qscale = (std::max)(1, (std::min)(31, qscale));
            ctx->qmin = 1;
            ctx->qmax = 31;
            ctx->global_quality = FF_QP2LAMBDA * qscale;
            ctx->flags |= AV_CODEC_FLAG_QSCALE;
        }
    } else if (name == "png") {
        if (opt.compressionQuality >= 0.0f)
            SetOptInt(ctx, "compression_level", lrintf(opt.compressionQuality * 9.0f));
    } else if (name == "webp") {
        if (lossless) SetOptInt(ctx, "lossless", 1);
        else if (quality >= 0.0f) SetOptInt(ctx, "quality", lrintf(quality * 100.0f));
    } else if (name == "avif") {
        SetOptInt(ctx, "cpu-used", 6);      // libaom: keep stills responsive
        SetOptInt(ctx, "row-mt", 1);        // libaom
        SetOptInt(ctx, "preset", 8);        // libsvtav1
        if (!multiFrame) SetOptInt(ctx, "still-picture", 1); // libaom
        if (lossless) {
            SetOptInt(ctx, "lossless", 1);  // libaom
            SetOptInt(ctx, "crf", 0);
        } else if (quality >= 0.0f) {
            SetOptInt(ctx, "crf", lrintf((1.0f - quality) * 50.0f));
            SetOptInt(ctx, "qp", lrintf((1.0f - quality) * 50.0f)); // librav1e
        }
    } else if (name == "heic") {
        SetOptStr(ctx, "preset", "fast");   // libx265
        if (lossless) {
            SetOptStr(ctx, "x265-params", "lossless=1");
            SetOptInt(ctx, "crf", 0);
        } else if (quality >= 0.0f) {
            SetOptInt(ctx, "crf", lrintf((1.0f - quality) * 51.0f));
        }
    } else if (name == "jxl") {
        SetOptInt(ctx, "effort", 5);
        if (lossless) {
            SetOptInt(ctx, "lossless", 1);
            SetOptDouble(ctx, "distance", 0.0);
            // libjxl (0.7-era) aborts on RGBA + lossless + non-modular
            // animated encodes; modular mode is the safe path.
            if (frameHasAlpha) SetOptInt(ctx, "modular", 1);
        } else if (quality >= 0.0f) {
            SetOptDouble(ctx, "distance", (1.0f - quality) * 15.0f);
        }
    } else if (name == "tiff") {
        if (lossless) SetOptStr(ctx, "compression_algo", "deflate");
    }
    // bmp/gif/qoi/tga/exr/dpx are lossless formats here: quality is ignored.
}

bool BgraHasAlpha(const std::vector<uint8_t>& bgra) {
    for (size_t i = 3; i < bgra.size(); i += 4) {
        if (bgra[i] != 0xFF) return true;
    }
    return false;
}

AVPixelFormat ChoosePixelFormat(const AVCodec* codec, const FormatDesc& desc,
                                UINT width, UINT height, bool frameHasAlpha) {
    if (strcmp(desc.info.name, "gif") == 0) return AV_PIX_FMT_PAL8;

    const void* configs = nullptr;
    int numConfigs = 0;
    avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                 &configs, &numConfigs);
    const AVPixelFormat* supported = (const AVPixelFormat*)configs;
    auto isSupported = [&](AVPixelFormat fmt) {
        if (!supported) return true; // nullptr = everything supported
        for (int i = 0; i < numConfigs; i++) {
            if (supported[i] == fmt) return true;
        }
        return false;
    };

    const bool odd = (width & 1) || (height & 1);
    const bool wantAlpha = desc.hasAlpha && frameHasAlpha;
    // Preference order: exact RGB(A) first for still-image codecs, YUV for
    // video-derived codecs (avif/heic/jpeg). Odd dimensions avoid 4:2:0.
    static const AVPixelFormat kAlphaPrefs[] = {
        AV_PIX_FMT_BGRA, AV_PIX_FMT_RGBA, AV_PIX_FMT_ARGB, AV_PIX_FMT_ABGR,
        AV_PIX_FMT_YUVA420P, AV_PIX_FMT_YUVA444P, AV_PIX_FMT_GBRAP,
        AV_PIX_FMT_GBRAPF32LE, AV_PIX_FMT_BGRA64LE, AV_PIX_FMT_RGBA64LE,
        AV_PIX_FMT_BGR24, AV_PIX_FMT_RGB24, AV_PIX_FMT_YUV420P,
        AV_PIX_FMT_YUV444P, AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRPF32LE,
        AV_PIX_FMT_RGB48LE, AV_PIX_FMT_GRAY8, AV_PIX_FMT_PAL8, AV_PIX_FMT_NV12,
    };
    static const AVPixelFormat kOpaquePrefs[] = {
        AV_PIX_FMT_BGR24, AV_PIX_FMT_RGB24, AV_PIX_FMT_BGRA, AV_PIX_FMT_RGBA,
        AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV444P,
        AV_PIX_FMT_YUV422P, AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRPF32LE,
        AV_PIX_FMT_RGB48LE, AV_PIX_FMT_GRAY8, AV_PIX_FMT_PAL8, AV_PIX_FMT_NV12,
    };
    static const AVPixelFormat kOddPrefs[] = {
        AV_PIX_FMT_BGR24, AV_PIX_FMT_RGB24, AV_PIX_FMT_BGRA, AV_PIX_FMT_RGBA,
        AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUVA444P, AV_PIX_FMT_YUV422P,
        AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRPF32LE, AV_PIX_FMT_GRAY8,
        AV_PIX_FMT_YUV420P, AV_PIX_FMT_PAL8,
    };
    const AVPixelFormat* prefs = odd ? kOddPrefs
                                 : (wantAlpha ? kAlphaPrefs : kOpaquePrefs);
    const size_t prefCount = odd ? (sizeof(kOddPrefs) / sizeof(kOddPrefs[0]))
                             : (wantAlpha ? (sizeof(kAlphaPrefs) / sizeof(kAlphaPrefs[0]))
                                          : (sizeof(kOpaquePrefs) / sizeof(kOpaquePrefs[0])));
    for (size_t i = 0; i < prefCount; i++) {
        if (isSupported(prefs[i])) return prefs[i];
    }
    if (supported && numConfigs > 0) return supported[0];
    return AV_PIX_FMT_BGRA;
}

// BGRA -> PAL8 with an exact palette when the frame has <=256 colours,
// otherwise a 3-3-2 colour cube. Palette entries are AV_PIX_FMT_RGB32
// (0xAARRGGBB) in data[1], per FFmpeg's PAL8 convention.
bool FillPal8Frame(AVFrame* frame, const std::vector<uint8_t>& bgra,
                   UINT width, UINT height) {
    std::unordered_map<uint32_t, uint8_t> paletteIndex;
    std::vector<uint32_t> palette;
    const size_t pixels = (size_t)width * height;
    bool exact = true;
    for (size_t i = 0; i < pixels; i++) {
        const uint8_t* p = &bgra[i * 4];
        uint32_t argb = ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) |
                        ((uint32_t)p[1] << 8) | (uint32_t)p[0];
        if (paletteIndex.find(argb) == paletteIndex.end()) {
            if (palette.size() >= 256) { exact = false; break; }
            paletteIndex[argb] = (uint8_t)palette.size();
            palette.push_back(argb);
        }
    }
    if (!exact) {
        palette.clear();
        for (int i = 0; i < 256; i++) {
            uint32_t r = (uint32_t)((i >> 5) & 7) * 255 / 7;
            uint32_t g = (uint32_t)((i >> 2) & 7) * 255 / 7;
            uint32_t b = (uint32_t)(i & 3) * 255 / 3;
            palette.push_back(0xFF000000u | (r << 16) | (g << 8) | b);
        }
    }
    memset(frame->data[1], 0, 256 * 4);
    memcpy(frame->data[1], palette.data(), palette.size() * 4);
    for (UINT y = 0; y < height; y++) {
        uint8_t* row = frame->data[0] + (size_t)y * frame->linesize[0];
        for (UINT x = 0; x < width; x++) {
            const uint8_t* p = &bgra[((size_t)y * width + x) * 4];
            if (exact) {
                uint32_t argb = ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) |
                                ((uint32_t)p[1] << 8) | (uint32_t)p[0];
                row[x] = paletteIndex[argb];
            } else {
                row[x] = (uint8_t)(((p[2] >> 5) << 5) | ((p[1] >> 5) << 2) | (p[0] >> 6));
            }
        }
    }
    return true;
}

} // namespace

// ============================================================================
// Public format-table helpers
// ============================================================================
const StarWicFormatInfo* StarWicEncoderFormats(size_t* pCount) {
    // The public rows are the first member of each descriptor; expose a
    // stable plain array so callers can index it directly.
    static const StarWicFormatInfo kPublic[kFormatCount] = {
        kFormats[0].info, kFormats[1].info, kFormats[2].info, kFormats[3].info,
        kFormats[4].info, kFormats[5].info, kFormats[6].info, kFormats[7].info,
        kFormats[8].info, kFormats[9].info, kFormats[10].info, kFormats[11].info,
        kFormats[12].info,
    };
    if (pCount) *pCount = kFormatCount;
    return kPublic;
}

bool StarWicContainerFormatForName(const char* name, GUID* pContainerFormat) {
    const FormatDesc* desc = FindDescByName(name);
    if (!desc) return false;
    if (pContainerFormat) *pContainerFormat = desc->info.containerFormat;
    return true;
}

const StarWicFormatInfo* StarWicFormatForContainer(const GUID& containerFormat) {
    const FormatDesc* desc = FindDescByContainer(containerFormat);
    return desc ? &desc->info : nullptr;
}

bool StarWicEncoderFormatAvailable(const GUID& containerFormat) {
    const FormatDesc* desc = FindDescByContainer(containerFormat);
    return desc && DescAvailable(*desc);
}

bool StarWicEncoderFormatAvailableByName(const char* name) {
    const FormatDesc* desc = FindDescByName(name);
    return desc && DescAvailable(*desc);
}

// ============================================================================
// CStarWicEncoder
// ============================================================================
CStarWicEncoder::CStarWicEncoder() : m_cRef(1) {
    DllAddRef();
}

CStarWicEncoder::CStarWicEncoder(const GUID& containerFormat) : m_cRef(1) {
    DllAddRef();
    SetContainerFormat(containerFormat);
}

CStarWicEncoder::CStarWicEncoder(const char* formatName) : m_cRef(1) {
    DllAddRef();
    SetFormatByName(formatName);
}

CStarWicEncoder::~CStarWicEncoder() {
    DllRelease();
}

IFACEMETHODIMP CStarWicEncoder::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IWICBitmapEncoder)) {
        *ppv = static_cast<IWICBitmapEncoder*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CStarWicEncoder::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG) CStarWicEncoder::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

HRESULT CStarWicEncoder::SetContainerFormat(const GUID& containerFormat) {
    if (containerFormat == GUID_ContainerFormatWmp) {
        // JPEG XR: FFmpeg has no encoder for it; do not claim it.
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
    if (!FindDescByContainer(containerFormat))
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_committed) return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    m_containerFormat = containerFormat;
    return S_OK;
}

HRESULT CStarWicEncoder::SetFormatByName(const char* formatName) {
    GUID container;
    if (!StarWicContainerFormatForName(formatName, &container))
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    return SetContainerFormat(container);
}

IFACEMETHODIMP CStarWicEncoder::Initialize(IStream* pIStream,
                                           WICBitmapEncoderCacheOption /*cacheOption*/) {
    if (!pIStream) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_stream) return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    // Cache option is ignored: output is always encoded to memory first and
    // flushed to the stream in Commit(), so a failed encode writes nothing.
    m_stream = pIStream;
    return S_OK;
}

IFACEMETHODIMP CStarWicEncoder::GetContainerFormat(GUID* pguidContainerFormat) {
    if (!pguidContainerFormat) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_lock);
    *pguidContainerFormat = m_containerFormat;
    return S_OK;
}

IFACEMETHODIMP CStarWicEncoder::GetEncoderInfo(IWICBitmapEncoderInfo** ppIEncoderInfo) {
    if (!ppIEncoderInfo) return E_INVALIDARG;
    *ppIEncoderInfo = nullptr;

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;

    ComPtr<IWICComponentInfo> compInfo;
    hr = factory->CreateComponentInfo(CLSID_StarPlayerWicEncoder, &compInfo);
    if (FAILED(hr)) return hr; // not registered yet

    return compInfo->QueryInterface(IID_PPV_ARGS(ppIEncoderInfo));
}

IFACEMETHODIMP CStarWicEncoder::SetColorContexts(UINT cCount, IWICColorContext**) {
    return (cCount == 0) ? S_OK : WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicEncoder::SetPalette(IWICPalette*) {
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicEncoder::SetThumbnail(IWICBitmapSource*) {
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicEncoder::SetPreview(IWICBitmapSource*) {
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicEncoder::CreateNewFrame(IWICBitmapFrameEncode** ppIFrameEncode,
                                               IPropertyBag2** ppIEncoderOptions) {
    if (!ppIFrameEncode) return E_INVALIDARG;
    *ppIFrameEncode = nullptr;
    if (ppIEncoderOptions) *ppIEncoderOptions = nullptr;

    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_stream) return WINCODEC_ERR_NOTINITIALIZED;
    if (m_committed) return WINCODEC_ERR_UNSUPPORTEDOPERATION;

    ComPtr<CStarWicFrameEncode> frame;
    frame.Attach(new (std::nothrow) CStarWicFrameEncode());
    if (!frame) return E_OUTOFMEMORY;
    ComPtr<CStarWicPropertyBag> bag;
    bag.Attach(new (std::nothrow) CStarWicPropertyBag());
    if (!bag) return E_OUTOFMEMORY;

    m_frames.push_back(frame);
    // The frame reads options from this bag in Initialize()/Commit(); hand
    // the caller the same bag so writes land where the frame looks.
    frame->Initialize(bag.Get());
    if (ppIEncoderOptions) {
        *ppIEncoderOptions = bag.Detach();
    }
    *ppIFrameEncode = frame.Detach();
    return S_OK;
}

IFACEMETHODIMP CStarWicEncoder::GetMetadataQueryWriter(
    IWICMetadataQueryWriter** ppIMetadataQueryWriter) {
    if (!ppIMetadataQueryWriter) return E_INVALIDARG;
    *ppIMetadataQueryWriter = new (std::nothrow) CStarWicMetadataWriter(&m_metadata, this, m_containerFormat);
    return *ppIMetadataQueryWriter ? S_OK : E_OUTOFMEMORY;
}

namespace {
// Animation delay/loop lookup: property-bag options first, then frame /
// encoder metadata tags ("FrameDelay" etc. in milliseconds, "LoopCount").
int TagInt(const StarMetadataBlobs& blobs, const char* const* names,
           size_t count) {
    for (size_t i = 0; i < count; ++i) {
        auto it = blobs.tags.find(names[i]);
        if (it != blobs.tags.end()) {
            char* end = nullptr;
            long v = strtol(it->second.c_str(), &end, 10);
            if (end != it->second.c_str() && v >= 0) return (int)v;
        }
    }
    return -1;
}
int FrameDelayMs(CStarWicFrameEncode* frame) {
    if (frame->Options().frameDelayMs >= 0) return frame->Options().frameDelayMs;
    static const char* const kNames[] = {"FrameDelay", "Delay",
                                         "FrameDuration", "Duration"};
    int v = TagInt(frame->MetadataBlobs(), kNames, 4);
    return v >= 0 ? v : 100; // default 10 fps
}

// Wrap a JPEG XL codestream in an ISOBMFF container carrying a `jxll`
// loop-count box (FFmpeg/libjxl_anim exposes no loop-count option; the
// codestream default is loop forever). Layout: signature box, ftyp,
// jxll, jxlc(codestream).
std::vector<uint8_t> WrapJxlLoopCount(const std::vector<uint8_t>& codestream,
                                      uint32_t loopCount) {
    std::vector<uint8_t> out;
    auto put32 = [&](uint32_t v) {
        out.push_back((uint8_t)(v >> 24));
        out.push_back((uint8_t)(v >> 16));
        out.push_back((uint8_t)(v >> 8));
        out.push_back((uint8_t)v);
    };
    auto putTag = [&](const char* t) { out.insert(out.end(), t, t + 4); };
    static const uint8_t kSig[12] = {0x00, 0x00, 0x00, 0x0C, 'J', 'X',
                                     'L',  ' ',  0x0D, 0x0A, 0x87, 0x0A};
    out.insert(out.end(), kSig, kSig + 12);
    put32(20); putTag("ftyp"); putTag("jxl "); put32(0); putTag("jxl ");
    put32(12); putTag("jxll"); put32(loopCount);
    put32((uint32_t)codestream.size() + 8); putTag("jxlc");
    out.insert(out.end(), codestream.begin(), codestream.end());
    return out;
}
} // namespace

HRESULT CStarWicEncoder::EncodeToMemory(std::vector<uint8_t>* pOut) {
    const FormatDesc* descPtr = FindDescByContainer(m_containerFormat);
    if (!descPtr) return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    const FormatDesc& desc = *descPtr;
    const bool multiFrame = m_frames.size() > 1;
    if (multiFrame && !desc.info.supportsMultipleFrames) {
        LogDebug(L"WicEncoder: %hs is single-frame only, %zu frames given",
                 desc.info.name, m_frames.size());
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    // Normalise every frame to BGRA up front; all frames must share a size.
    std::vector<std::vector<uint8_t>> bgraFrames;
    UINT width = 0, height = 0;
    bool anyAlpha = false;
    for (auto& frame : m_frames) {
        frame->RefreshOptions();
        if (!frame->IsComplete()) return WINCODEC_ERR_NOTINITIALIZED;
        if (width == 0) {
            width = frame->Width();
            height = frame->Height();
        } else if (frame->Width() != width || frame->Height() != height) {
            return E_INVALIDARG;
        }
        std::vector<uint8_t> bgra;
        if (!frame->CopyBgra(&bgra)) return E_OUTOFMEMORY;
        anyAlpha = anyAlpha || BgraHasAlpha(bgra);
        bgraFrames.push_back(std::move(bgra));
    }
    const StarWicEncodeOptions& options = m_frames[0]->Options();

    const AVCodec* codec = FindEncoder(desc, multiFrame);
    if (!codec) {
        LogDebug(L"WicEncoder: no FFmpeg encoder for %hs in this build", desc.info.name);
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
    const AVOutputFormat* oformat = FindMuxer(desc, multiFrame, codec);
    if (!oformat) {
        LogDebug(L"WicEncoder: no FFmpeg muxer %hs for %hs", desc.info.muxerName,
                 desc.info.name);
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    AVCodecContext* codecCtx = avcodec_alloc_context3(codec);
    if (!codecCtx) return E_OUTOFMEMORY;
    codecCtx->width = (int)width;
    codecCtx->height = (int)height;
    codecCtx->pix_fmt = ChoosePixelFormat(codec, desc, width, height, anyAlpha);
    const bool isJxlAnim = multiFrame && strcmp(desc.info.name, "jxl") == 0;
    if (isJxlAnim) {
        // Millisecond time base so frame delays map 1:1 onto PTS deltas
        // (libjxl_anim derives durations from PTS differences).
        codecCtx->time_base = {1, 1000};
        codecCtx->framerate = {1000, 100};
    } else {
        codecCtx->time_base = {1, 10};
        codecCtx->framerate = {10, 1};
    }
    codecCtx->gop_size = 1; // every frame a keyframe (stills / animation)
    codecCtx->max_b_frames = 0;
    codecCtx->thread_count = 1;
    codecCtx->color_primaries = AVCOL_PRI_BT709;
    codecCtx->color_trc = AVCOL_TRC_IEC61966_2_1;
    codecCtx->colorspace = AVCOL_SPC_BT709;
    codecCtx->color_range = (strcmp(desc.info.name, "jpeg") == 0)
                                ? AVCOL_RANGE_JPEG
                                : AVCOL_RANGE_MPEG;
    ApplyOptions(codecCtx, desc, options, multiFrame, anyAlpha);

    HRESULT result = E_FAIL;
    AVFormatContext* fmtCtx = nullptr;
    AVIOContext* avioCtx = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
    SwsContext* sws = nullptr;
    MemOut memOut;

    auto cleanup = [&]() {
        if (sws) sws_freeContext(sws);
        if (pkt) av_packet_free(&pkt);
        if (frame) av_frame_free(&frame);
        if (fmtCtx) avformat_free_context(fmtCtx);
        if (avioCtx) {
            av_freep(&avioCtx->buffer);
            avio_context_free(&avioCtx);
        }
        avcodec_free_context(&codecCtx);
    };

    int ret = avcodec_open2(codecCtx, codec, nullptr);
    if (ret < 0) {
        LogAvError("avcodec_open2", ret);
        cleanup();
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

    std::string filename = std::string("starplayer.") + desc.info.extension;
    ret = avformat_alloc_output_context2(&fmtCtx, oformat, nullptr, filename.c_str());
    if (ret < 0 || !fmtCtx) {
        LogAvError("avformat_alloc_output_context2", ret);
        cleanup();
        return E_FAIL;
    }
    fmtCtx->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (strcmp(oformat->name, "image2pipe") == 0 && fmtCtx->priv_data) {
        av_opt_set(fmtCtx->priv_data, "update", "1", 0); // single image, no pattern
    }

    const int kAvioBufSize = 32768;
    uint8_t* avioBuf = (uint8_t*)av_malloc(kAvioBufSize);
    if (!avioBuf) { cleanup(); return E_OUTOFMEMORY; }
    avioCtx = avio_alloc_context(avioBuf, kAvioBufSize, 1, &memOut,
                                 nullptr, MemOutWrite, MemOutSeek);
    if (!avioCtx) {
        av_free(avioBuf);
        cleanup();
        return E_OUTOFMEMORY;
    }
    fmtCtx->pb = avioCtx;

    AVStream* stream = avformat_new_stream(fmtCtx, nullptr);
    if (!stream) { cleanup(); return E_OUTOFMEMORY; }
    ret = avcodec_parameters_from_context(stream->codecpar, codecCtx);
    if (ret < 0) { LogAvError("avcodec_parameters_from_context", ret); cleanup(); return E_FAIL; }
    stream->time_base = codecCtx->time_base;
    stream->avg_frame_rate = codecCtx->framerate;
    stream->r_frame_rate = codecCtx->framerate;

    {   // v2.8.0 metadata tags -> FFmpeg container metadata (AVIF/HEIC/JXL/...)
        StarMetadataBlobs merged = m_metadata;
        if (!m_frames.empty()) for (auto& kv : m_frames[0]->MetadataBlobs().tags) merged.tags[kv.first] = kv.second;
        for (auto& kv : merged.tags) av_dict_set(&fmtCtx->metadata, kv.first.c_str(), kv.second.c_str(), 0);
    }
    ret = avformat_write_header(fmtCtx, nullptr);
    if (ret < 0) { LogAvError("avformat_write_header", ret); cleanup(); return E_FAIL; }

    frame = av_frame_alloc();
    pkt = av_packet_alloc();
    if (!frame || !pkt) { cleanup(); return E_OUTOFMEMORY; }
    frame->format = codecCtx->pix_fmt;
    frame->width = (int)width;
    frame->height = (int)height;
    ret = av_frame_get_buffer(frame, 32);
    if (ret < 0) { LogAvError("av_frame_get_buffer", ret); cleanup(); return E_FAIL; }

    if (codecCtx->pix_fmt != AV_PIX_FMT_PAL8) {
        sws = sws_getContext((int)width, (int)height, AV_PIX_FMT_BGRA,
                             (int)width, (int)height, codecCtx->pix_fmt,
                             SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws) {
            LogDebug(L"WicEncoder: swscale BGRA -> %d unsupported", (int)codecCtx->pix_fmt);
            cleanup();
            return WINCODEC_ERR_UNSUPPORTEDOPERATION;
        }
    }

    auto drainPackets = [&]() -> int {
        for (;;) {
            int r = avcodec_receive_packet(codecCtx, pkt);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return 0;
            if (r < 0) return r;
            av_packet_rescale_ts(pkt, codecCtx->time_base, stream->time_base);
            pkt->stream_index = stream->index;
            r = av_interleaved_write_frame(fmtCtx, pkt); // takes ownership
            if (r < 0) return r;
        }
    };

    int64_t jxlPtsMs = 0;
    for (size_t i = 0; i < bgraFrames.size(); i++) {
        ret = av_frame_make_writable(frame);
        if (ret < 0) break;
        if (codecCtx->pix_fmt == AV_PIX_FMT_PAL8) {
            FillPal8Frame(frame, bgraFrames[i], width, height);
        } else {
            const uint8_t* srcData[4] = {bgraFrames[i].data(), nullptr, nullptr, nullptr};
            int srcLinesize[4] = {(int)width * 4, 0, 0, 0};
            sws_scale(sws, srcData, srcLinesize, 0, (int)height,
                      frame->data, frame->linesize);
        }
        if (isJxlAnim) {
            int delayMs = FrameDelayMs(m_frames[i].Get());
            if (delayMs <= 0) delayMs = 1;
            frame->pts = jxlPtsMs;
            frame->duration = delayMs;
            jxlPtsMs += delayMs;
        } else {
            frame->pts = (int64_t)i;
            frame->duration = 1;
        }
        ret = avcodec_send_frame(codecCtx, frame);
        if (ret < 0) break;
        ret = drainPackets();
        if (ret < 0) break;
    }
    if (ret >= 0) {
        ret = avcodec_send_frame(codecCtx, nullptr); // flush delayed frames
        if (ret >= 0) ret = drainPackets();
    }
    if (ret < 0) {
        LogAvError("encode", ret);
        cleanup();
        return E_FAIL;
    }

    ret = av_write_trailer(fmtCtx);
    if (ret < 0) {
        LogAvError("av_write_trailer", ret);
        cleanup();
        return E_FAIL;
    }
    avio_flush(avioCtx);
    if (memOut.data.empty()) {
        LogDebug(L"WicEncoder: %hs encoder produced no output", desc.info.name);
        cleanup();
        return E_FAIL;
    }
    *pOut = std::move(memOut.data);
    if (isJxlAnim) {
        // Loop count: encoder metadata, then any frame's option/tag.
        static const char* const kLoopNames[] = {"LoopCount",
                                                 "AnimationLoopCount"};
        int loopCount = TagInt(m_metadata, kLoopNames, 2);
        for (auto& f : m_frames) {
            if (loopCount >= 0) break;
            if (f->Options().loopCount >= 0) loopCount = f->Options().loopCount;
            else loopCount = TagInt(f->MetadataBlobs(), kLoopNames, 2);
        }
        if (loopCount > 0) *pOut = WrapJxlLoopCount(*pOut, (uint32_t)loopCount);
    }
    result = S_OK;
    cleanup();
    return result;
}

IFACEMETHODIMP CStarWicEncoder::Commit() {
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_stream) return WINCODEC_ERR_NOTINITIALIZED;
    if (m_committed) return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    if (m_frames.empty()) return WINCODEC_ERR_FRAMEMISSING;
    for (auto& frame : m_frames) {
        if (!frame->IsComplete()) return WINCODEC_ERR_NOTINITIALIZED;
    }

    std::vector<uint8_t> encoded;
    HRESULT hr = S_OK;
    const StarWicFormatInfo* fmtInfo = StarWicFormatForContainer(m_containerFormat);
    if (fmtInfo && std::string(fmtInfo->name) == "tiff" && m_frames.size() > 1) {
        // v2.8.0 multipage TIFF: native uncompressed multi-IFD writer
        // (FFmpeg image2pipe would concatenate single-page TIFFs).
        auto put16 = [&](std::vector<uint8_t>& o, uint16_t v){ o.push_back(v & 0xFF); o.push_back(v >> 8); };
        auto put32 = [&](std::vector<uint8_t>& o, uint32_t v){ for (int i=0;i<4;i++) o.push_back((v >> (8*i)) & 0xFF); };
        auto set32 = [&](std::vector<uint8_t>& o, size_t pos, uint32_t v){ for (int i=0;i<4;i++) o[pos+i] = (v >> (8*i)) & 0xFF; };
        encoded = {'I','I',42,0, 8,0,0,0};
        size_t prevIfdNextPos = 4;
        for (auto& frame : m_frames) {
            std::vector<uint8_t> bgra;
            if (!frame->CopyBgra(&bgra)) return E_FAIL;
            UINT W = frame->Width(), H = frame->Height();
            while (encoded.size() % 2) encoded.push_back(0);
            size_t ifdPos = encoded.size();
            set32(encoded, prevIfdNextPos, (uint32_t)ifdPos);
            const int kTags = 10;
            size_t stripPos = ifdPos + 2 + kTags * 12 + 4 + 8; // + BitsPerSample array
            put16(encoded, kTags);
            auto tag = [&](uint16_t id, uint16_t type, uint32_t count, uint32_t val){
                put16(encoded, id); put16(encoded, type); put32(encoded, count); put32(encoded, val);
            };
            tag(256, 4, 1, W);                 // ImageWidth
            tag(257, 4, 1, H);                 // ImageLength
            tag(258, 3, 4, (uint32_t)(ifdPos + 2 + kTags * 12 + 4)); // BitsPerSample -> array
            tag(259, 3, 1, 1);                 // Compression none
            tag(262, 3, 1, 2);                 // Photometric RGB
            tag(273, 4, 1, (uint32_t)stripPos);// StripOffsets
            tag(277, 3, 1, 4);                 // SamplesPerPixel
            tag(278, 4, 1, H);                 // RowsPerStrip
            tag(279, 4, 1, W * H * 4);         // StripByteCounts
            tag(338, 3, 1, 2);                 // ExtraSamples unassociated alpha
            prevIfdNextPos = encoded.size();
            put32(encoded, 0);                 // next IFD (patched)
            for (int i = 0; i < 4; i++) put16(encoded, 8);
            for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
                encoded.push_back(bgra[i+2]); encoded.push_back(bgra[i+1]);
                encoded.push_back(bgra[i+0]); encoded.push_back(bgra[i+3]);
            }
        }
    } else {
        hr = EncodeToMemory(&encoded);
        if (FAILED(hr)) return hr;
    }
    {   // v2.8.0 embed EXIF/XMP/ICC (best effort; image still commits)
        StarMetadataBlobs merged = m_metadata;
        if (!m_frames.empty()) {
            auto& fb = m_frames[0]->MetadataBlobs();
            for (auto& kv : fb.tags) merged.tags[kv.first] = kv.second;
            if (merged.exif.empty()) merged.exif = fb.exif;
            if (merged.xmp.empty()) merged.xmp = fb.xmp;
            if (merged.icc.empty()) merged.icc = fb.icc;
        }
        if (fmtInfo && (!merged.tags.empty() || !merged.exif.empty() || !merged.xmp.empty() || !merged.icc.empty())) {
            std::string err;
            if (!StarEmbedMetadata(fmtInfo->name, encoded, merged, err))
                LogDebug(L"WicEncoder: metadata embed skipped for %hs: %hs", fmtInfo->name, err.c_str());
        }
    }

    size_t offset = 0;
    while (offset < encoded.size()) {
        ULONG chunk = (ULONG)(std::min)(encoded.size() - offset, (size_t)0x40000000);
        ULONG written = 0;
        hr = m_stream->Write(encoded.data() + offset, chunk, &written);
        if (FAILED(hr)) return hr;
        if (written == 0) return E_FAIL;
        offset += written;
    }
    m_stream->Commit(STGC_DEFAULT); // best effort; not all streams support it
    m_committed = true;
    return S_OK;
}
