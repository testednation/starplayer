#include "WicDecoder.h"
#include "WicMetadata.h"
#include "WicSvgPdf.h"
#include "WicMetadataEmbed.h"
#include <cstring>

// ============================================================================
// In-Memory AVIO Context for FFmpeg image stream decoding
// ============================================================================
struct WicMemIO {
    const uint8_t* data;
    size_t size;
    size_t pos;
};

static int WicMemRead(void* opaque, uint8_t* buf, int bufSize) {
    WicMemIO* io = reinterpret_cast<WicMemIO*>(opaque);
    if (!io || io->pos >= io->size) return AVERROR_EOF;
    size_t avail = io->size - io->pos;
    size_t toRead = (std::min)((size_t)bufSize, avail);
    memcpy(buf, io->data + io->pos, toRead);
    io->pos += toRead;
    return (int)toRead;
}

static int64_t WicMemSeek(void* opaque, int64_t offset, int whence) {
    WicMemIO* io = reinterpret_cast<WicMemIO*>(opaque);
    if (!io) return -1;
    if (whence == AVSEEK_SIZE) return (int64_t)io->size;
    int64_t newPos = 0;
    if (whence == SEEK_SET) newPos = offset;
    else if (whence == SEEK_CUR) newPos = (int64_t)io->pos + offset;
    else if (whence == SEEK_END) newPos = (int64_t)io->size + offset;
    else return -1;
    if (newPos < 0 || (size_t)newPos > io->size) return -1;
    io->pos = (size_t)newPos;
    return newPos;
}

// ============================================================================
// CStarWicFrameDecode
// ============================================================================
CStarWicFrameDecode::CStarWicFrameDecode(UINT width, UINT height, std::vector<uint8_t>&& bgra)
    : m_cRef(1), m_width(width), m_height(height), m_bgra(std::move(bgra)) {
    DllAddRef();
}

CStarWicFrameDecode::~CStarWicFrameDecode() {
    DllRelease();
}

IFACEMETHODIMP CStarWicFrameDecode::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) ||
        riid == __uuidof(IWICBitmapSource) ||
        riid == __uuidof(IWICBitmapFrameDecode)) {
        *ppv = static_cast<IWICBitmapFrameDecode*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CStarWicFrameDecode::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG) CStarWicFrameDecode::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarWicFrameDecode::GetSize(UINT* puiWidth, UINT* puiHeight) {
    if (!puiWidth || !puiHeight) return E_INVALIDARG;
    *puiWidth = m_width;
    *puiHeight = m_height;
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameDecode::GetPixelFormat(WICPixelFormatGUID* pPixelFormat) {
    if (!pPixelFormat) return E_INVALIDARG;
    *pPixelFormat = GUID_WICPixelFormat32bppBGRA;
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameDecode::GetResolution(double* pDpiX, double* pDpiY) {
    if (!pDpiX || !pDpiY) return E_INVALIDARG;
    *pDpiX = 96.0;
    *pDpiY = 96.0;
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameDecode::CopyPalette(IWICPalette*) {
    return WINCODEC_ERR_PALETTEUNAVAILABLE;
}

IFACEMETHODIMP CStarWicFrameDecode::CopyPixels(const WICRect* prc, UINT cbStride, UINT cbBufferSize, BYTE* pbBuffer) {
    if (!pbBuffer) return E_INVALIDARG;
    UINT x = 0, y = 0, w = m_width, h = m_height;
    if (prc) {
        if (prc->X < 0 || prc->Y < 0 || prc->Width < 0 || prc->Height < 0) return E_INVALIDARG;
        x = (UINT)prc->X;
        y = (UINT)prc->Y;
        w = (UINT)prc->Width;
        h = (UINT)prc->Height;
        if (x + w > m_width || y + h > m_height) return E_INVALIDARG;
    }
    if (w == 0 || h == 0) return S_OK;

    UINT rowBytes = w * 4;
    if (cbStride < rowBytes) return E_INVALIDARG;
    if ((uint64_t)(h - 1) * cbStride + rowBytes > cbBufferSize) return WINCODEC_ERR_INSUFFICIENTBUFFER;

    const size_t srcStride = (size_t)m_width * 4;
    for (UINT row = 0; row < h; row++) {
        const uint8_t* pSrc = m_bgra.data() + ((size_t)(y + row) * srcStride) + ((size_t)x * 4);
        BYTE* pDst = pbBuffer + (size_t)row * cbStride;
        memcpy(pDst, pSrc, rowBytes);
    }
    return S_OK;
}

void CStarWicFrameDecode::SetMetadata(std::vector<std::pair<std::wstring,std::wstring>> md,
                                      std::vector<uint8_t> exif, std::vector<uint8_t> xmp, std::vector<uint8_t> icc) {
    m_metadata = std::move(md); m_exif = std::move(exif); m_xmp = std::move(xmp); m_icc = std::move(icc);
}
void CStarWicFrameDecode::SetThumbnail(ComPtr<CStarWicFrameDecode> thumb) { m_thumbnail = thumb; }

IFACEMETHODIMP CStarWicFrameDecode::GetMetadataQueryReader(IWICMetadataQueryReader** ppIMetadataQueryReader) {
    if (!ppIMetadataQueryReader) return E_INVALIDARG;
    std::vector<std::pair<std::wstring,std::wstring>> merged = m_metadata;
    for (auto& kv : m_frameMetadata) {
        bool replaced = false;
        for (auto& e : merged) {
            if (e.first == kv.first) { e.second = kv.second; replaced = true; break; }
        }
        if (!replaced) merged.push_back(kv);
    }
    *ppIMetadataQueryReader = CreateStarWicMetadataReader(merged, m_exif, m_xmp, m_icc);
    return *ppIMetadataQueryReader ? S_OK : E_OUTOFMEMORY;
}

IFACEMETHODIMP CStarWicFrameDecode::GetColorContexts(UINT cCount, IWICColorContext** ppIColorContexts, UINT* pcActualCount) {
    if (!pcActualCount) return E_INVALIDARG;
    *pcActualCount = m_icc.empty() ? 0 : 1;
    if (m_icc.empty() || cCount == 0 || !ppIColorContexts) return S_OK;
    ppIColorContexts[0] = nullptr;
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) return S_OK;
    ComPtr<IWICColorContext> ctx;
    if (FAILED(factory->CreateColorContext(&ctx)) || !ctx) return S_OK;
    if (FAILED(ctx->InitializeFromMemory(m_icc.data(), (UINT)m_icc.size()))) { *pcActualCount = 0; return S_OK; }
    ppIColorContexts[0] = ctx.Detach();
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameDecode::GetThumbnail(IWICBitmapSource** ppIThumbnail) {
    if (!ppIThumbnail) return E_INVALIDARG;
    *ppIThumbnail = nullptr;
    if (!m_thumbnail) return WINCODEC_ERR_CODECNOTHUMBNAIL;
    return m_thumbnail->QueryInterface(IID_PPV_ARGS(ppIThumbnail));
}

// ============================================================================
// CStarWicDecoder
// ============================================================================
CStarWicDecoder::CStarWicDecoder() : m_cRef(1) {
    DllAddRef();
}

CStarWicDecoder::~CStarWicDecoder() {
    DllRelease();
}

IFACEMETHODIMP CStarWicDecoder::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IWICBitmapDecoder)) {
        *ppv = static_cast<IWICBitmapDecoder*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CStarWicDecoder::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG) CStarWicDecoder::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

bool CStarWicDecoder::MatchesSupportedMagic(const uint8_t* h, size_t len) {
    if (!h || len < 4) return false;

    // WebP: "RIFF....WEBP"
    if (len >= 12 && memcmp(h, "RIFF", 4) == 0 && memcmp(h + 8, "WEBP", 4) == 0) return true;
    // ISOBMFF: AVIF / HEIC / HEIF / Canon CR3 ("....ftyp" + brand)
    if (len >= 12 && memcmp(h + 4, "ftyp", 4) == 0) {
        if (memcmp(h + 8, "avif", 4) == 0 || memcmp(h + 8, "avis", 4) == 0 ||
            memcmp(h + 8, "heic", 4) == 0 || memcmp(h + 8, "heix", 4) == 0 ||
            memcmp(h + 8, "hevc", 4) == 0 || memcmp(h + 8, "hevx", 4) == 0 ||
            memcmp(h + 8, "mif1", 4) == 0 || memcmp(h + 8, "msf1", 4) == 0 ||
            memcmp(h + 8, "crx ", 4) == 0)
            return true;
    }
    // JPEG XL: codestream FF 0A or container 00 00 00 0C 4A 58 4C 20 0D 0A 87 0A
    if (h[0] == 0xFF && h[1] == 0x0A) return true;
    if (len >= 12 && h[0] == 0x00 && h[1] == 0x00 && h[2] == 0x00 && h[3] == 0x0C &&
        memcmp(h + 4, "JXL ", 4) == 0) return true;
    // OpenEXR: 76 2F 31 01
    if (h[0] == 0x76 && h[1] == 0x2F && h[2] == 0x31 && h[3] == 0x01) return true;
    // DPX / Cineon: "SDPX", "XPDS", or 80 2A 5F D7
    if (memcmp(h, "SDPX", 4) == 0 || memcmp(h, "XPDS", 4) == 0) return true;
    if (h[0] == 0x80 && h[1] == 0x2A && h[2] == 0x5F && h[3] == 0xD7) return true;
    // QOI: "qoif"
    if (memcmp(h, "qoif", 4) == 0) return true;
    // Photoshop PSD / PSB: "8BPS"
    if (memcmp(h, "8BPS", 4) == 0) return true;
    // DirectDraw Surface DDS: "DDS "
    if (memcmp(h, "DDS ", 4) == 0) return true;
    // Khronos KTX texture: AB 4B 54 58 20
    if (len >= 5 && h[0] == 0xAB && h[1] == 0x4B && h[2] == 0x54 && h[3] == 0x58 && h[4] == 0x20) return true;
    // Radiance HDR: "#?RADIANCE" or "#?RGBE"
    if (len >= 10 && memcmp(h, "#?RADIANCE", 10) == 0) return true;
    if (len >= 6 && memcmp(h, "#?RGBE", 6) == 0) return true;
    // JPEG 2000 container (00 00 00 0C 6A 50 20 20) or raw J2K codestream (FF 4F FF 51)
    if (len >= 12 && h[0] == 0x00 && h[1] == 0x00 && h[2] == 0x00 && h[3] == 0x0C &&
        memcmp(h + 4, "jP  ", 4) == 0) return true;
    if (h[0] == 0xFF && h[1] == 0x4F && h[2] == 0xFF && h[3] == 0x51) return true;
    // Netpbm & Portable FloatMap: P1..P7, PF, Pf followed by whitespace
    if (h[0] == 'P' && ((h[1] >= '1' && h[1] <= '7') || h[1] == 'F' || h[1] == 'f') &&
        (h[2] == '\n' || h[2] == '\r' || h[2] == ' ' || h[2] == '\t')) return true;
    // Silicon Graphics SGI: 01 DA
    if (h[0] == 0x01 && h[1] == 0xDA && (h[2] == 0 || h[2] == 1)) return true;
    // Sun Raster: 59 A6 6A 95
    if (h[0] == 0x59 && h[1] == 0xA6 && h[2] == 0x6A && h[3] == 0x95) return true;
    // ZSoft PCX: 0A (00|02|03|04|05) 01
    if (h[0] == 0x0A && (h[1] <= 5) && h[2] == 0x01) return true;
    // FITS Astronomy Image: "SIMPLE  ="
    if (len >= 9 && memcmp(h, "SIMPLE  =", 9) == 0) return true;
    // Amiga IFF / ILBM: "FORM....ILBM" or "FORM....PBM "
    if (len >= 12 && memcmp(h, "FORM", 4) == 0 && (memcmp(h + 8, "ILBM", 4) == 0 || memcmp(h + 8, "PBM ", 4) == 0)) return true;
    // Camera RAW proprietary headers (Olympus ORF, Panasonic RW2, Fujifilm RAF, Sigma X3F)
    if (memcmp(h, "IIRO", 4) == 0 || memcmp(h, "IIRS", 4) == 0) return true;
    if (h[0] == 'I' && h[1] == 'I' && h[2] == 0x55 && h[3] == 0x00) return true;
    if (len >= 15 && memcmp(h, "FUJIFILMCCD-RAW", 15) == 0) return true;
    if (memcmp(h, "FOVb", 4) == 0) return true;
    // XPM: "/* XPM */"
    if (len >= 9 && memcmp(h, "/* XPM */", 9) == 0) return true;


    // ---- v2.7.0: stock formats (replace stock WIC too) ----
    if (len >= 8 && memcmp(h, "\x89PNG\r\n\x1a\n", 8) == 0) return true;              // PNG/APNG
    if (h[0] == 0xFF && h[1] == 0xD8 && h[2] == 0xFF) return true;                    // JPEG / JPEG-LS / MPO
    if (h[0] == 'B' && h[1] == 'M' && len >= 14) return true;                         // BMP/DIB
    if (len >= 6 && (memcmp(h, "GIF87a", 6) == 0 || memcmp(h, "GIF89a", 6) == 0)) return true;
    if (memcmp(h, "II*\0", 4) == 0 || memcmp(h, "MM\0*", 4) == 0) return true;        // TIFF + TIFF-based RAW (DNG/CR2/NEF/ARW/PEF/SRW/IIQ/3FR/FFF/RWL/NRW/BAY/ERF/KDC/MOS/MRW)
    if (h[0] == 0 && h[1] == 0 && (h[2] == 1 || h[2] == 2) && h[3] == 0) return true; // ICO/CUR
    if (len >= 12 && memcmp(h + 4, "ftyp", 4) == 0 &&
        (memcmp(h + 8, "jpx ", 4) == 0 || memcmp(h + 8, "jp2 ", 4) == 0)) return true;
    // KTX2: AB 4B 54 58 20 32 30 BB
    if (len >= 8 && h[0] == 0xAB && h[1] == 'K' && h[2] == 'T' && h[3] == 'X' && h[4] == ' ' && h[5] == '2') return true;
    // MNG/JNG: 8A 4D 4E 47 / 8B 4A 4E 47
    if (len >= 4 && ((h[0] == 0x8A && memcmp(h + 1, "MNG", 3) == 0) || (h[0] == 0x8B && memcmp(h + 1, "JNG", 3) == 0))) return true;
    // XCF: "gimp xcf"
    if (len >= 8 && memcmp(h, "gimp xcf", 8) == 0) return true;
    // DICOM: 128-byte preamble + "DICM" (checked in QueryCapability with bigger header; also bare)
    if (len >= 132 && memcmp(h + 128, "DICM", 4) == 0) return true;
    // XBM: "#define"
    if (len >= 7 && memcmp(h, "#define", 7) == 0) return true;
    // WBMP: type 0x00, fixed header 0x00 (weak magic; extension arbitration decides)
    // Canon CRW: "II\x1a\0" + "HEAPCCDR" at 6
    if (len >= 14 && h[0] == 'I' && h[1] == 'I' && h[2] == 0x1A && memcmp(h + 6, "HEAPCCDR", 8) == 0) return true;
    // Minolta MRW: "\0MRM" ; Kodak KDC/DCR TIFF-based (covered above)
    if (memcmp(h, "\0MRM", 4) == 0) return true;
    // JPEG XR / HDP: "II\xbc\0"
    if (h[0] == 'I' && h[1] == 'I' && h[2] == 0xBC && h[3] == 0x00) return true;
    // v2.8.0 SVG / PDF / EPS / SVGZ
    if (StarIsPdf(h, len) || StarIsSvg(h, len) || StarIsSvgz(h, len)) return true;
    if (len >= 4 && memcmp(h, "%!PS", 4) == 0) return true;
    // FLIF: "FLIF" (FFmpeg has no FLIF decoder in most builds; QueryCapability only, decode may fail cleanly)
    // TGA plausible header (no magic): colormap type 0/1, image type, bpp 8/16/24/32
    if (len >= 18 && (h[1] == 0 || h[1] == 1) &&
        (h[2] == 1 || h[2] == 2 || h[2] == 3 || h[2] == 9 || h[2] == 10 || h[2] == 11) &&
        (h[16] == 8 || h[16] == 16 || h[16] == 24 || h[16] == 32) &&
        (h[12] | (h[13] << 8)) > 0 && (h[14] | (h[15] << 8)) > 0) return true;
    return false;
}

IFACEMETHODIMP CStarWicDecoder::QueryCapability(IStream* pIStream, DWORD* pdwCapability) {
    if (!pIStream || !pdwCapability) return E_INVALIDARG;
    *pdwCapability = 0;

    // Save stream position
    LARGE_INTEGER zero = {};
    ULARGE_INTEGER origPos = {};
    HRESULT hr = pIStream->Seek(zero, STREAM_SEEK_CUR, &origPos);
    if (FAILED(hr)) return hr;

    pIStream->Seek(zero, STREAM_SEEK_SET, nullptr);
    static uint8_t hdr[8192];
    ULONG cbRead = 0;
    pIStream->Read(hdr, sizeof(hdr), &cbRead);

    // Restore stream position
    LARGE_INTEGER restorePos = {};
    restorePos.QuadPart = (LONGLONG)origPos.QuadPart;
    pIStream->Seek(restorePos, STREAM_SEEK_SET, nullptr);

    if (MatchesSupportedMagic(hdr, cbRead)) {
        *pdwCapability = WICBitmapDecoderCapabilityCanDecodeAllImages |
                         WICBitmapDecoderCapabilityCanDecodeSomeImages;
        return S_OK;
    }
    return WINCODEC_ERR_BADHEADER;
}


// Native TGA fallback: FFmpeg has a targa decoder but no probeable demuxer
// for headerless TGA, so decode uncompressed/RLE truecolor, gray and
// colormapped TGA ourselves.
static bool TryDecodeTga(const std::vector<uint8_t>& d,
                         std::vector<ComPtr<CStarWicFrameDecode>>& frames) {
    if (d.size() < 18) return false;
    uint8_t idLen = d[0], cmapType = d[1], imgType = d[2];
    uint16_t cmapStart = d[3] | (d[4] << 8);
    uint16_t cmapLen = d[5] | (d[6] << 8);
    uint8_t cmapDepth = d[7];
    uint16_t w = d[12] | (d[13] << 8);
    uint16_t h = d[14] | (d[15] << 8);
    uint8_t bpp = d[16], desc = d[17];
    if (!w || !h || w > 16384 || h > 16384) return false;
    bool rle = (imgType == 9 || imgType == 10 || imgType == 11);
    if (!(imgType == 1 || imgType == 2 || imgType == 3 || rle)) return false;
    if (!(bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32)) return false;
    size_t pos = 18 + idLen;
    std::vector<uint8_t> cmap;
    if (cmapType == 1) {
        size_t cmapBytes = (size_t)cmapLen * ((cmapDepth + 7) / 8);
        if (pos + cmapBytes > d.size()) return false;
        cmap.assign(d.begin() + pos, d.begin() + pos + cmapBytes);
        pos += cmapBytes;
    }
    int bytesPP = bpp / 8;
    std::vector<uint8_t> pixels;
    pixels.reserve((size_t)w * h * bytesPP);
    size_t total = (size_t)w * h;
    if (!rle) {
        if (pos + total * bytesPP > d.size()) return false;
        pixels.assign(d.begin() + pos, d.begin() + pos + total * bytesPP);
    } else {
        while (pixels.size() < total * bytesPP) {
            if (pos >= d.size()) return false;
            uint8_t hdr = d[pos++];
            size_t count = (hdr & 0x7F) + 1;
            if (hdr & 0x80) {
                if (pos + bytesPP > d.size()) return false;
                for (size_t i = 0; i < count; i++)
                    pixels.insert(pixels.end(), d.begin() + pos, d.begin() + pos + bytesPP);
                pos += bytesPP;
            } else {
                if (pos + count * bytesPP > d.size()) return false;
                pixels.insert(pixels.end(), d.begin() + pos, d.begin() + pos + count * bytesPP);
                pos += count * bytesPP;
            }
        }
    }
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    bool topOrigin = (desc & 0x20) != 0;
    for (uint16_t y = 0; y < h; y++) {
        uint16_t srcY = topOrigin ? y : (h - 1 - y);
        for (uint16_t x = 0; x < w; x++) {
            const uint8_t* s = &pixels[((size_t)srcY * w + x) * bytesPP];
            uint8_t* o = &bgra[((size_t)y * w + x) * 4];
            if (imgType == 1 || imgType == 9) { // colormapped
                uint32_t idx = (bpp == 8) ? s[0] : (s[0] | (s[1] << 8));
                idx = idx >= cmapStart ? idx - cmapStart : 0;
                int cb = (cmapDepth + 7) / 8;
                if ((size_t)(idx + 1) * cb > cmap.size()) { o[0]=o[1]=o[2]=0; o[3]=255; continue; }
                const uint8_t* c = &cmap[(size_t)idx * cb];
                if (cmapDepth == 32) { o[0]=c[0]; o[1]=c[1]; o[2]=c[2]; o[3]=c[3]; }
                else if (cmapDepth == 24) { o[0]=c[0]; o[1]=c[1]; o[2]=c[2]; o[3]=255; }
                else { uint16_t v=c[0]|(c[1]<<8); o[0]=(v&31)<<3; o[1]=((v>>5)&31)<<3; o[2]=((v>>10)&31)<<3; o[3]=(v&0x8000)?255:0; }
            } else if (bpp == 32) { o[0]=s[0]; o[1]=s[1]; o[2]=s[2]; o[3]=s[3]; }
            else if (bpp == 24) { o[0]=s[0]; o[1]=s[1]; o[2]=s[2]; o[3]=255; }
            else if (bpp == 16 && (imgType == 2 || imgType == 10)) {
                uint16_t v=s[0]|(s[1]<<8); o[0]=(v&31)<<3; o[1]=((v>>5)&31)<<3; o[2]=((v>>10)&31)<<3; o[3]=(v&0x8000)?255:0;
            } else { o[0]=o[1]=o[2]=s[0]; o[3]=255; } // gray 8 / gray+alpha low byte
        }
    }
    ComPtr<CStarWicFrameDecode> frame;
    frame.Attach(new (std::nothrow) CStarWicFrameDecode(w, h, std::move(bgra)));
    if (!frame) return false;
    frames.push_back(frame);
    return true;
}


// v2.8.0 native multipage TIFF decode (FFmpeg tiff_pipe reads only IFD0).
// Handles uncompressed 8bpc gray/RGB/RGBA pages; returns false otherwise so
// the FFmpeg path still handles compressed/single-page TIFF.
static bool TryDecodeTiffMultipage(const std::vector<uint8_t>& d,
                                   std::vector<ComPtr<CStarWicFrameDecode>>& frames) {
    if (d.size() < 8) return false;
    bool le;
    if (d[0]=='I' && d[1]=='I' && d[2]==42 && d[3]==0) le = true;
    else if (d[0]=='M' && d[1]=='M' && d[2]==0 && d[3]==42) le = false;
    else return false;
    auto rd16 = [&](size_t o)->uint32_t{ return le ? (d[o]|(d[o+1]<<8)) : ((d[o]<<8)|d[o+1]); };
    auto rd32 = [&](size_t o)->uint32_t{ return le ? (d[o]|(d[o+1]<<8)|(d[o+2]<<16)|((uint32_t)d[o+3]<<24))
                                                   : (((uint32_t)d[o]<<24)|(d[o+1]<<16)|(d[o+2]<<8)|d[o+3]); };
    uint32_t ifdOff = rd32(4);
    std::vector<ComPtr<CStarWicFrameDecode>> out;
    for (int page = 0; page < 64 && ifdOff && ifdOff + 2 <= d.size(); page++) {
        uint32_t n = rd16(ifdOff);
        if (ifdOff + 2 + (size_t)n * 12 + 4 > d.size()) return false;
        uint32_t W=0,H=0,comp=1,spp=1,rowsPerStrip=0xFFFFFFFF;
        std::vector<uint32_t> stripOff, stripBytes, bits;
        for (uint32_t i = 0; i < n; i++) {
            size_t e = ifdOff + 2 + (size_t)i * 12;
            uint32_t tag = rd16(e), type = rd16(e+2), count = rd32(e+4);
            size_t valOff = e + 8;
            uint32_t typeSize = (type==3?2:(type==4?4:(type==5?8:1)));
            if ((uint64_t)count * typeSize > 4) { valOff = rd32(e+8); if (valOff + (size_t)count*typeSize > d.size()) return false; }
            auto vals = [&]{
                std::vector<uint32_t> v;
                for (uint32_t j = 0; j < count; j++)
                    v.push_back(type==3 ? rd16(valOff + j*2) : type==4 ? rd32(valOff + j*4) : d[valOff+j]);
                return v;
            };
            switch (tag) {
                case 256: W = vals()[0]; break;
                case 257: H = vals()[0]; break;
                case 258: bits = vals(); break;
                case 259: comp = vals()[0]; break;
                case 273: stripOff = vals(); break;
                case 277: spp = vals()[0]; break;
                case 278: rowsPerStrip = vals()[0]; break;
                case 279: stripBytes = vals(); break;
            }
        }
        if (!W || !H || W > 16384 || H > 16384 || comp != 1 || stripOff.empty()) return false;
        if (bits.empty()) bits = {8};
        for (uint32_t b : bits) if (b != 8) return false;
        if (!(spp==1 || spp==3 || spp==4)) return false;
        std::vector<uint8_t> bgra((size_t)W*H*4, 255);
        uint32_t row = 0;
        for (size_t s = 0; s < stripOff.size() && row < H; s++) {
            uint32_t rows = (rowsPerStrip==0xFFFFFFFF) ? H : rowsPerStrip;
            if (row + rows > H) rows = H - row;
            size_t need = (size_t)W * rows * spp;
            if (stripOff[s] + need > d.size()) return false;
            const uint8_t* src = d.data() + stripOff[s];
            for (uint32_t y = 0; y < rows; y++)
                for (uint32_t x = 0; x < W; x++) {
                    const uint8_t* px = src + ((size_t)y*W + x) * spp;
                    uint8_t* o = &bgra[((size_t)(row+y)*W + x) * 4];
                    if (spp == 1) { o[0]=o[1]=o[2]=px[0]; o[3]=255; }
                    else { o[0]=px[2]; o[1]=px[1]; o[2]=px[0]; o[3]= spp==4 ? px[3] : 255; }
                }
            row += rows;
        }
        if (row < H) return false;
        ComPtr<CStarWicFrameDecode> fr;
        fr.Attach(new (std::nothrow) CStarWicFrameDecode(W, H, std::move(bgra)));
        if (!fr) return false;
        out.push_back(fr);
        ifdOff = rd32(ifdOff + 2 + (size_t)n * 12);
    }
    if (out.size() < 2) return false; // single page: FFmpeg path is richer
    frames = out;
    return true;
}

// JPEG XL codestream (FF 0A) or ISOBMFF container signature.
static bool IsJxlData(const std::vector<uint8_t>& d) {
    if (d.size() >= 2 && d[0] == 0xFF && d[1] == 0x0A) return true;
    return d.size() >= 12 && d[0] == 0 && d[1] == 0 && d[2] == 0 && d[3] == 0x0C &&
           memcmp(d.data() + 4, "JXL ", 4) == 0;
}

// Loop count from a JXL container `jxll` box; -1 when absent (codestream
// files carry it in basic info, which FFmpeg does not expose).
static int ParseJxllLoopCount(const std::vector<uint8_t>& d) {
    if (d.size() < 12 || memcmp(d.data() + 4, "JXL ", 4) != 0) return -1;
    auto be32 = [&](size_t o) -> uint32_t {
        return (uint32_t(d[o]) << 24) | (uint32_t(d[o + 1]) << 16) |
               (uint32_t(d[o + 2]) << 8) | d[o + 3];
    };
    size_t pos = 12;
    while (pos + 8 <= d.size()) {
        uint64_t boxSize = be32(pos);
        size_t header = 8;
        if (boxSize == 1) {
            if (pos + 16 > d.size()) break;
            boxSize = (uint64_t(be32(pos + 8)) << 32) | be32(pos + 12);
            header = 16;
        } else if (boxSize == 0) {
            boxSize = d.size() - pos;
        }
        if (boxSize < header) break;
        if (memcmp(d.data() + pos + 4, "jxll", 4) == 0 &&
            pos + header + 4 <= d.size())
            return (int)be32(pos + header);
        if (boxSize > d.size() - pos) break;
        pos += (size_t)boxSize;
    }
    return -1;
}

static bool PushFrameBgra(std::vector<ComPtr<CStarWicFrameDecode>>& frames,
                          AVFrame* f) {
    if (!f || f->width <= 0 || f->height <= 0) return false;
    SwsContext* sws = sws_getContext(
        f->width, f->height, (AVPixelFormat)f->format,
        f->width, f->height, AV_PIX_FMT_BGRA,
        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) return false;
    std::vector<uint8_t> bgra((size_t)f->width * (size_t)f->height * 4);
    uint8_t* dstData[4] = { bgra.data(), nullptr, nullptr, nullptr };
    int dstLinesize[4] = { f->width * 4, 0, 0, 0 };
    sws_scale(sws, f->data, f->linesize, 0, f->height, dstData, dstLinesize);
    sws_freeContext(sws);
    ComPtr<CStarWicFrameDecode> wicFrame;
    wicFrame.Attach(new (std::nothrow) CStarWicFrameDecode(
        (UINT)f->width, (UINT)f->height, std::move(bgra)));
    if (!wicFrame) return false;
    frames.push_back(wicFrame);
    return true;
}

// Direct libjxl_anim/libjxl codec decode of the whole buffer. The
// jpegxl_anim demuxer cannot probe very small animated files (stream
// size stays unknown); feeding the codestream straight to the decoder
// still yields every frame, just without timestamps/delays.
static bool TryDecodeJxlDirect(const std::vector<uint8_t>& data,
                               std::vector<ComPtr<CStarWicFrameDecode>>& frames) {
    const AVCodec* codec = avcodec_find_decoder_by_name("libjxl_anim");
    if (!codec) codec = avcodec_find_decoder_by_name("libjxl");
    if (!codec) return false;
    AVCodecContext* decCtx = avcodec_alloc_context3(codec);
    if (!decCtx) return false;
    bool ok = false;
    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    if (pkt && frame && avcodec_open2(decCtx, codec, nullptr) == 0 &&
        av_new_packet(pkt, (int)data.size()) == 0) {
        memcpy(pkt->data, data.data(), data.size());
        const int MAX_FRAMES = 32;
        if (avcodec_send_packet(decCtx, pkt) == 0) {
            while ((int)frames.size() < MAX_FRAMES &&
                   avcodec_receive_frame(decCtx, frame) == 0)
                PushFrameBgra(frames, frame);
        }
        if ((int)frames.size() < MAX_FRAMES) {
            avcodec_send_packet(decCtx, nullptr);
            while ((int)frames.size() < MAX_FRAMES &&
                   avcodec_receive_frame(decCtx, frame) == 0)
                PushFrameBgra(frames, frame);
        }
        ok = !frames.empty();
    }
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&decCtx);
    return ok;
}

// Codestream payload of a JXL ISOBMFF container (jxlc box, or jxlp
// partial boxes with a 4-byte index prefix). Empty for codestream input.
static std::vector<uint8_t> ExtractJxlCodestream(const std::vector<uint8_t>& d) {
    std::vector<uint8_t> out;
    if (d.size() < 12 || memcmp(d.data() + 4, "JXL ", 4) != 0) return out;
    auto be32 = [&](size_t o) -> uint32_t {
        return (uint32_t(d[o]) << 24) | (uint32_t(d[o + 1]) << 16) |
               (uint32_t(d[o + 2]) << 8) | d[o + 3];
    };
    size_t pos = 12;
    while (pos + 8 <= d.size()) {
        uint64_t boxSize = be32(pos);
        size_t header = 8;
        if (boxSize == 1) {
            if (pos + 16 > d.size()) break;
            boxSize = (uint64_t(be32(pos + 8)) << 32) | be32(pos + 12);
            header = 16;
        } else if (boxSize == 0) {
            boxSize = d.size() - pos;
        }
        if (boxSize < header || boxSize > d.size() - pos) break;
        const uint8_t* type = d.data() + pos + 4;
        size_t payload = pos + header;
        size_t payloadLen = (size_t)boxSize - header;
        if (memcmp(type, "jxlc", 4) == 0) {
            out.insert(out.end(), d.begin() + payload,
                       d.begin() + payload + payloadLen);
        } else if (memcmp(type, "jxlp", 4) == 0 && payloadLen > 4) {
            out.insert(out.end(), d.begin() + payload + 4,
                       d.begin() + payload + payloadLen);
        }
        pos += (size_t)boxSize;
    }
    return out;
}

bool CStarWicDecoder::DecodeMemoryBuffer(const std::vector<uint8_t>& data) {
    if (data.size() < 4) return false;

    // JXL container: the jpegxl_anim demuxer returns the whole codestream
    // as one packet, losing per-frame timing. Decode the extracted
    // codestream instead (packet pts/durations intact), then re-attach
    // the container's loop count.
    if (IsJxlData(data)) {
        std::vector<uint8_t> codestream = ExtractJxlCodestream(data);
        if (!codestream.empty() && DecodeMemoryBuffer(codestream)) {
            int loopCount = ParseJxllLoopCount(data);
            if (loopCount >= 0) {
                m_metadata.push_back(
                    {L"LoopCount", std::to_wstring(loopCount)});
                for (auto& fr : m_frames) {
                    fr->SetMetadata(m_metadata, m_exif, m_xmp, m_icc);
                }
            }
            return true;
        }
        m_frames.clear();
    }

    WicMemIO memIo = { data.data(), data.size(), 0 };
    const int AVIO_BUF_SZ = 32768;
    uint8_t* avioBuf = (uint8_t*)av_malloc(AVIO_BUF_SZ);
    if (!avioBuf) return false;

    AVIOContext* avioCtx = avio_alloc_context(avioBuf, AVIO_BUF_SZ, 0, &memIo, WicMemRead, nullptr, WicMemSeek);
    if (!avioCtx) {
        av_free(avioBuf);
        return false;
    }

    AVFormatContext* fmtCtx = avformat_alloc_context();
    if (!fmtCtx) {
        avio_context_free(&avioCtx);
        return false;
    }
    fmtCtx->pb = avioCtx;
    fmtCtx->flags |= AVFMT_FLAG_CUSTOM_IO;

    // Hint demuxer when magic bytes identify a specific image2pipe format
    const bool isJxl = IsJxlData(data);
    const AVInputFormat* hintFmt = nullptr;
    if (isJxl)
        hintFmt = av_find_input_format("jpegxl_anim");
    else if (data.size() >= 12 && memcmp(data.data(), "RIFF", 4) == 0 && memcmp(data.data() + 8, "WEBP", 4) == 0)
        hintFmt = av_find_input_format("webp_pipe");
    else if (data.size() >= 4 && memcmp(data.data(), "qoif", 4) == 0)
        hintFmt = av_find_input_format("qoi_pipe");
    else if (data.size() >= 4 && memcmp(data.data(), "8BPS", 4) == 0)
        hintFmt = av_find_input_format("psd_pipe");
    else if (data.size() >= 4 && memcmp(data.data(), "DDS ", 4) == 0)
        hintFmt = av_find_input_format("dds_pipe");
    else if (data.size() >= 4 && data[0] == 0x76 && data[1] == 0x2F && data[2] == 0x31 && data[3] == 0x01)
        hintFmt = av_find_input_format("exr_pipe");
    else if (data.size() >= 2 && data[0] == 'P' && data[1] >= '4' && data[1] <= '7')
        hintFmt = av_find_input_format("ppm_pipe");
    else if (data.size() >= 8 && memcmp(data.data(), "\x89PNG", 4) == 0)
        hintFmt = av_find_input_format("png_pipe");
    else if (data.size() >= 3 && data[0] == 0xFF && data[1] == 0xD8)
        hintFmt = av_find_input_format("jpeg_pipe");
    else if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M')
        hintFmt = av_find_input_format("bmp_pipe");
    else if (data.size() >= 6 && memcmp(data.data(), "GIF8", 4) == 0)
        hintFmt = av_find_input_format("gif");
    else if (data.size() >= 4 && (memcmp(data.data(), "II*\0", 4) == 0 || memcmp(data.data(), "MM\0*", 4) == 0))
        hintFmt = av_find_input_format("tiff_pipe");
    else if (data.size() >= 8 && memcmp(data.data(), "gimp xcf", 8) == 0)
        hintFmt = av_find_input_format("xcf_pipe");
    else if (data.size() >= 132 && memcmp(data.data() + 128, "DICM", 4) == 0)
        hintFmt = av_find_input_format("dicom");
    // TGA has no header magic; footer "TRUEVISION-XFILE.*\0" or plausible header
    else if (data.size() >= 26 &&
             (memcmp(data.data() + data.size() - 18, "TRUEVISION-XFILE", 16) == 0 ||
              ((data[1] == 0 || data[1] == 1) &&
               (data[2] == 1 || data[2] == 2 || data[2] == 3 || data[2] == 9 || data[2] == 10 || data[2] == 11) &&
               (data[16] == 8 || data[16] == 16 || data[16] == 24 || data[16] == 32))))
        hintFmt = av_find_input_format("image2");

    int ret = avformat_open_input(&fmtCtx, "", hintFmt, nullptr);
    if (ret < 0 && hintFmt != nullptr) {
        // Clean up first AVIO before retrying with full autodetect
        if (avioCtx) {
            av_freep(&avioCtx->buffer);
            avio_context_free(&avioCtx);
        }
        memIo.pos = 0;
        fmtCtx = avformat_alloc_context();
        if (fmtCtx) {
            avioBuf = (uint8_t*)av_malloc(AVIO_BUF_SZ);
            avioCtx = avio_alloc_context(avioBuf, AVIO_BUF_SZ, 0, &memIo, WicMemRead, nullptr, WicMemSeek);
            fmtCtx->pb = avioCtx;
            fmtCtx->flags |= AVFMT_FLAG_CUSTOM_IO;
            ret = avformat_open_input(&fmtCtx, "", nullptr, nullptr);
        }
    }

    if (ret < 0 || !fmtCtx) {
        if (avioCtx) avio_context_free(&avioCtx);
        return false;
    }

    bool ok = false;
    AVDictionary* probeOpts = nullptr;
    if (isJxl) {
        // jpegxl_anim defaults to ~0 analyze duration and then cannot
        // determine the stream size of animated files.
        av_dict_set(&probeOpts, "analyzeduration", "10000000", 0);
        av_dict_set(&probeOpts, "probesize", "10000000", 0);
    }
    int probeRet = avformat_find_stream_info(fmtCtx, &probeOpts);
    av_dict_free(&probeOpts);
    if (probeRet >= 0) {
        // v2.7.0 metadata: container + stream tags, EXIF/XMP/ICC side data
        m_metadata.clear(); m_exif.clear(); m_xmp.clear(); m_icc.clear();
        auto collectTags = [&](AVDictionary* md) {
            AVDictionaryEntry* e = nullptr;
            while ((e = av_dict_get(md, "", e, AV_DICT_IGNORE_SUFFIX)) != nullptr) {
                if (e->key && e->value) m_metadata.push_back({ Utf8ToWide(e->key), Utf8ToWide(e->value) });
            }
        };
        collectTags(fmtCtx->metadata);
        for (unsigned int i = 0; i < fmtCtx->nb_streams; i++) {
            collectTags(fmtCtx->streams[i]->metadata);
            AVPacketSideData* sd = nullptr;
            int nsd = 0;
            // codecpar coded side data (newer FFmpeg) + stream side data fallback via packet below
            (void)sd; (void)nsd;
        }
        int vIdx = -1;
        for (unsigned int i = 0; i < fmtCtx->nb_streams; i++) {
            if (fmtCtx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                vIdx = (int)i;
                break;
            }
        }
        if (vIdx >= 0) {
            const AVCodec* codec = avcodec_find_decoder(fmtCtx->streams[vIdx]->codecpar->codec_id);
            if (codec) {
                AVCodecContext* decCtx = avcodec_alloc_context3(codec);
                if (decCtx) {
                    avcodec_parameters_to_context(decCtx, fmtCtx->streams[vIdx]->codecpar);
                    // libjxl_anim decoder only emits frame pts/duration
                    // when pkt_timebase is set (demuxer sends one packet
                    // for the whole animation).
                    decCtx->pkt_timebase = fmtCtx->streams[vIdx]->time_base;
                    if (avcodec_open2(decCtx, codec, nullptr) == 0) {
                        AVPacket* pkt = av_packet_alloc();
                        AVFrame* frame = av_frame_alloc();
                        const int MAX_FRAMES = 32; // Cap animated sequences for memory safety
                        // Animation timing (stream time_base units), in
                        // decode order; AV_NOPTS_VALUE when unknown.
                        std::vector<int64_t> framePts, frameDur;
                        std::vector<int64_t> pktPts, pktDur;
                        AVRational streamTb = fmtCtx->streams[vIdx]->time_base;

                        auto pushDecodedFrame = [&](AVFrame* f) {
                            if (PushFrameBgra(m_frames, f)) {
                                framePts.push_back(f->pts);
                                frameDur.push_back(f->duration);
                            }
                        };

                        while (av_read_frame(fmtCtx, pkt) >= 0 && (int)m_frames.size() < MAX_FRAMES) {
                            if (pkt->stream_index == vIdx) {
                                pktPts.push_back(pkt->pts);
                                pktDur.push_back(pkt->duration);
                                if (avcodec_send_packet(decCtx, pkt) == 0) {
                                    while (avcodec_receive_frame(decCtx, frame) == 0 && (int)m_frames.size() < MAX_FRAMES) {
                                        pushDecodedFrame(frame);
                                    }
                                }
                            }
                            av_packet_unref(pkt);
                        }
                        // Flush decoder for single-frame/B-frame still images (AVIF/HEIC!)
                        if ((int)m_frames.size() < MAX_FRAMES) {
                            avcodec_send_packet(decCtx, nullptr);
                            while (avcodec_receive_frame(decCtx, frame) == 0 && (int)m_frames.size() < MAX_FRAMES) {
                                pushDecodedFrame(frame);
                            }
                        }

                        av_frame_free(&frame);
                        av_packet_free(&pkt);
                        int loopCount = isJxl ? ParseJxllLoopCount(data) : -1;
                        if (loopCount >= 0)
                            m_metadata.push_back(
                                {L"LoopCount", std::to_wstring(loopCount)});
                        for (auto& fr : m_frames) fr->SetMetadata(m_metadata, m_exif, m_xmp, m_icc);
                        // Per-frame animation delays in milliseconds:
                        // explicit duration, else PTS delta to the next
                        // frame; the last frame repeats the previous delay.
                        // Some decoders drop packet timing on frames;
                        // fall back to packet pts/duration when the
                        // counts line up one-to-one.
                        bool frameTiming = false;
                        for (int64_t p : framePts)
                            if (p != AV_NOPTS_VALUE) frameTiming = true;
                        if (!frameTiming && pktPts.size() == m_frames.size()) {
                            framePts = pktPts;
                            frameDur = pktDur;
                        }
                        if (m_frames.size() > 1 && streamTb.num > 0 &&
                            streamTb.den > 0) {
                            auto toMs = [&](int64_t v) -> int64_t {
                                return av_rescale_q(v, streamTb, {1, 1000});
                            };
                            std::vector<int64_t> delays(m_frames.size(), -1);
                            for (size_t i = 0; i < m_frames.size(); ++i) {
                                if (i < frameDur.size() && frameDur[i] > 0)
                                    delays[i] = toMs(frameDur[i]);
                                else if (i + 1 < framePts.size() &&
                                         framePts[i] != AV_NOPTS_VALUE &&
                                         framePts[i + 1] != AV_NOPTS_VALUE &&
                                         framePts[i + 1] > framePts[i])
                                    delays[i] = toMs(framePts[i + 1] - framePts[i]);
                            }
                            for (size_t i = 1; i < delays.size(); ++i)
                                if (delays[i] < 0) delays[i] = delays[i - 1];
                            for (size_t i = 0; i < m_frames.size(); ++i) {
                                if (delays[i] < 0) continue;
                                std::wstring v = std::to_wstring(delays[i]);
                                std::vector<std::pair<std::wstring,
                                                      std::wstring>> fm = {
                                    {L"FrameDelay", v}, {L"Delay", v}};
                                if (loopCount >= 0)
                                    fm.push_back({L"LoopCount",
                                                  std::to_wstring(loopCount)});
                                m_frames[i]->SetFrameMetadata(fm);
                            }
                        }
                        ok = !m_frames.empty();
                    }
                    avcodec_free_context(&decCtx);
                }
            }
        }
    }

    avformat_close_input(&fmtCtx);
    if (avioCtx) {
        av_freep(&avioCtx->buffer);
        avio_context_free(&avioCtx);
    }
    if (!ok && isJxl && m_frames.empty()) {
        // Small animated JXL the demuxer could not probe: decode the
        // codestream directly (frames yes, delays no).
        if (TryDecodeJxlDirect(data, m_frames)) {
            int loopCount = ParseJxllLoopCount(data);
            if (loopCount >= 0) {
                m_metadata.push_back({L"LoopCount", std::to_wstring(loopCount)});
                for (auto& fr : m_frames)
                    fr->SetFrameMetadata(
                        {{L"LoopCount", std::to_wstring(loopCount)}});
            }
            for (auto& fr : m_frames)
                fr->SetMetadata(m_metadata, m_exif, m_xmp, m_icc);
            ok = true;
        }
    }
    return ok;
}

bool CStarWicDecoder::DecodeSvgPdfEps(const std::vector<uint8_t>& data) {
    m_frames.clear(); m_metadata.clear(); m_exif.clear(); m_xmp.clear(); m_icc.clear();
    auto pushImg = [&](StarRasterImage& img) -> bool {
        if (img.width <= 0 || img.height <= 0 || img.bgra.size() != (size_t)img.width * img.height * 4) return false;
        ComPtr<CStarWicFrameDecode> fr;
        fr.Attach(new (std::nothrow) CStarWicFrameDecode((UINT)img.width, (UINT)img.height, std::move(img.bgra)));
        if (!fr) return false;
        m_frames.push_back(fr); return true;
    };
    if (StarIsPdf(data.data(), data.size())) {
        m_containerFormat = GUID_ContainerFormatStarPdf;
        std::string err; int pages = StarPdfPageCount(data.data(), data.size(), err);
        if (pages <= 0) return false;
        if (pages > 64) pages = 64; // memory cap; page count beyond is a documented gap
        for (int i = 0; i < pages; i++) {
            StarRasterImage img;
            if (!StarRenderPdfPage(data.data(), data.size(), i, 0, 0, img)) return i > 0;
            if (!pushImg(img)) return i > 0;
        }
        m_metadata.push_back({L"Format", L"PDF"});
        return !m_frames.empty();
    }
    if (StarIsSvg(data.data(), data.size()) || StarIsSvgz(data.data(), data.size())) {
        m_containerFormat = GUID_ContainerFormatStarSvg;
        StarRasterImage img;
        if (!StarRenderSvg(data.data(), data.size(), 0, 0, img)) return false;
        m_metadata.push_back({L"Format", L"SVG"});
        return pushImg(img);
    }
    if (data.size() >= 4 && memcmp(data.data(), "%!PS", 4) == 0) {
        m_containerFormat = GUID_ContainerFormatStarEps;
        StarRasterImage img;
        if (!StarRenderEps(data.data(), data.size(), 0, 0, img)) return false;
        m_metadata.push_back({L"Format", L"EPS"});
        return pushImg(img);
    }
    return false;
}

// v2.8.0: extract EXIF/XMP/ICC/thumbnail blobs from the encoded bytes and
// attach to decoder + frames (JPEG/PNG/WebP/TIFF/GIF).
static void AttachExtractedMetadata(CStarWicDecoder* self,
    std::vector<std::pair<std::wstring,std::wstring>>& metadata,
    std::vector<uint8_t>& exif, std::vector<uint8_t>& xmp, std::vector<uint8_t>& icc,
    std::vector<ComPtr<CStarWicFrameDecode>>& frames,
    const std::vector<uint8_t>& data);

IFACEMETHODIMP CStarWicDecoder::Initialize(IStream* pIStream, WICDecodeOptions) {
    if (!pIStream) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_lock);
    m_frames.clear();

    LARGE_INTEGER zero = {};
    HRESULT hr = pIStream->Seek(zero, STREAM_SEEK_SET, nullptr);
    if (FAILED(hr)) return hr;

    std::vector<uint8_t> data;
    const size_t MAX_IMAGE_BYTES = 256 * 1024 * 1024; // 256 MB safety cap (16-bit EXR/PSD/RAW)
    uint8_t chunk[65536];
    ULONG cbRead = 0;
    while (SUCCEEDED(pIStream->Read(chunk, sizeof(chunk), &cbRead)) && cbRead > 0) {
        if (data.size() + cbRead > MAX_IMAGE_BYTES) return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
        data.insert(data.end(), chunk, chunk + cbRead);
    }

    if (data.empty()) return WINCODEC_ERR_BADHEADER;
    if (DecodeSvgPdfEps(data)) return S_OK;
    if (TryDecodeTiffMultipage(data, m_frames)) {
        AttachExtractedMetadata(this, m_metadata, m_exif, m_xmp, m_icc, m_frames, data);
        return S_OK;
    }
    if (!DecodeMemoryBuffer(data) && !TryDecodeTga(data, m_frames)) return WINCODEC_ERR_COMPONENTINITIALIZEFAILURE;
    AttachExtractedMetadata(this, m_metadata, m_exif, m_xmp, m_icc, m_frames, data);
    return S_OK;
}

IFACEMETHODIMP CStarWicDecoder::GetContainerFormat(GUID* pguidContainerFormat) {
    if (!pguidContainerFormat) return E_INVALIDARG;
    *pguidContainerFormat = m_containerFormat;
    return S_OK;
}

IFACEMETHODIMP CStarWicDecoder::GetDecoderInfo(IWICBitmapDecoderInfo** ppIDecoderInfo) {
    if (!ppIDecoderInfo) return E_INVALIDARG;
    *ppIDecoderInfo = nullptr;

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;

    ComPtr<IWICComponentInfo> compInfo;
    hr = factory->CreateComponentInfo(CLSID_StarPlayerWicDecoder, &compInfo);
    if (FAILED(hr)) return hr;

    return compInfo->QueryInterface(IID_PPV_ARGS(ppIDecoderInfo));
}

IFACEMETHODIMP CStarWicDecoder::CopyPalette(IWICPalette*) {
    return WINCODEC_ERR_PALETTEUNAVAILABLE;
}

IFACEMETHODIMP CStarWicDecoder::GetMetadataQueryReader(IWICMetadataQueryReader** ppIMetadataQueryReader) {
    if (!ppIMetadataQueryReader) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_lock);
    *ppIMetadataQueryReader = CreateStarWicMetadataReader(m_metadata, m_exif, m_xmp, m_icc);
    return *ppIMetadataQueryReader ? S_OK : E_OUTOFMEMORY;
}

IFACEMETHODIMP CStarWicDecoder::GetPreview(IWICBitmapSource** ppIBitmapSource) {
    if (!ppIBitmapSource) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_frames.empty()) return WINCODEC_ERR_NOTINITIALIZED;
    return m_frames[0]->QueryInterface(IID_PPV_ARGS(ppIBitmapSource));
}

IFACEMETHODIMP CStarWicDecoder::GetColorContexts(UINT cCount, IWICColorContext** pp, UINT* pcActualCount) {
    if (!pcActualCount) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_frames.empty()) { *pcActualCount = 0; return S_OK; }
    return m_frames[0]->GetColorContexts(cCount, pp, pcActualCount);
}

IFACEMETHODIMP CStarWicDecoder::GetThumbnail(IWICBitmapSource** ppIThumbnail) {
    if (!ppIThumbnail) return E_INVALIDARG;
    *ppIThumbnail = nullptr;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_frames.empty()) return WINCODEC_ERR_CODECNOTHUMBNAIL;
    return m_frames[0]->GetThumbnail(ppIThumbnail);
}

IFACEMETHODIMP CStarWicDecoder::GetFrameCount(UINT* pCount) {
    if (!pCount) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_lock);
    *pCount = (UINT)m_frames.size();
    return S_OK;
}

IFACEMETHODIMP CStarWicDecoder::GetFrame(UINT index, IWICBitmapFrameDecode** ppIBitmapFrame) {
    if (!ppIBitmapFrame) return E_INVALIDARG;
    *ppIBitmapFrame = nullptr;
    std::lock_guard<std::mutex> lock(m_lock);
    if (index >= m_frames.size()) return WINCODEC_ERR_FRAMEMISSING;
    return m_frames[index]->QueryInterface(IID_PPV_ARGS(ppIBitmapFrame));
}

static void AttachExtractedMetadata(CStarWicDecoder*,
    std::vector<std::pair<std::wstring,std::wstring>>& metadata,
    std::vector<uint8_t>& exif, std::vector<uint8_t>& xmp, std::vector<uint8_t>& icc,
    std::vector<ComPtr<CStarWicFrameDecode>>& frames,
    const std::vector<uint8_t>& data) {
    StarMetadataBlobs blobs;
    if (!StarExtractMetadata(data.data(), data.size(), blobs)) return;
    if (!blobs.exif.empty()) exif = blobs.exif;
    if (!blobs.xmp.empty()) xmp = blobs.xmp;
    if (!blobs.icc.empty()) icc = blobs.icc;
    for (auto& kv : blobs.tags) {
        std::wstring k = Utf8ToWide(kv.first), v = Utf8ToWide(kv.second);
        bool dup = false;
        for (auto& e : metadata) if (e.first == k) { dup = true; break; }
        if (!dup) metadata.push_back({k, v});
    }
    // Embedded JPEG thumbnail -> decode via a nested Star decoder (no recursion:
    // thumbnail JPEGs carry no further thumbnail in practice).
    ComPtr<CStarWicFrameDecode> thumbFrame;
    static thread_local int thumbDepth = 0;
    if (!blobs.thumbnailJpeg.empty() && thumbDepth == 0) {
        thumbDepth++;
        CStarWicDecoder nested;
        IStream* s = SHCreateMemStream(blobs.thumbnailJpeg.data(), (UINT)blobs.thumbnailJpeg.size());
        if (s) {
            if (SUCCEEDED(nested.Initialize(s, WICDecodeMetadataCacheOnDemand))) {
                IWICBitmapFrameDecode* f = nullptr;
                if (SUCCEEDED(nested.GetFrame(0, &f)) && f) {
                    thumbFrame = static_cast<CStarWicFrameDecode*>(f);
                    f->Release();
                }
            }
            s->Release();
        }
        thumbDepth--;
    }
    for (auto& fr : frames) {
        fr->SetMetadata(metadata, exif, xmp, icc);
        if (thumbFrame) fr->SetThumbnail(thumbFrame);
    }
}
