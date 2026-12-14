#include "WicDecoder.h"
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

IFACEMETHODIMP CStarWicFrameDecode::GetMetadataQueryReader(IWICMetadataQueryReader** ppIMetadataQueryReader) {
    if (ppIMetadataQueryReader) *ppIMetadataQueryReader = nullptr;
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicFrameDecode::GetColorContexts(UINT, IWICColorContext**, UINT* pcActualCount) {
    if (!pcActualCount) return E_INVALIDARG;
    *pcActualCount = 0;
    return S_OK;
}

IFACEMETHODIMP CStarWicFrameDecode::GetThumbnail(IWICBitmapSource** ppIThumbnail) {
    if (ppIThumbnail) *ppIThumbnail = nullptr;
    return WINCODEC_ERR_CODECNOTHUMBNAIL;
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
    uint8_t hdr[32] = {};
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

bool CStarWicDecoder::DecodeMemoryBuffer(const std::vector<uint8_t>& data) {
    if (data.size() < 4) return false;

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
    const AVInputFormat* hintFmt = nullptr;
    if (data.size() >= 12 && memcmp(data.data(), "RIFF", 4) == 0 && memcmp(data.data() + 8, "WEBP", 4) == 0)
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
    if (avformat_find_stream_info(fmtCtx, nullptr) >= 0) {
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
                    if (avcodec_open2(decCtx, codec, nullptr) == 0) {
                        AVPacket* pkt = av_packet_alloc();
                        AVFrame* frame = av_frame_alloc();
                        const int MAX_FRAMES = 32; // Cap animated sequences for memory safety

                        auto pushDecodedFrame = [&](AVFrame* f) {
                            if (!f || f->width <= 0 || f->height <= 0) return;
                            SwsContext* sws = sws_getContext(
                                f->width, f->height, (AVPixelFormat)f->format,
                                f->width, f->height, AV_PIX_FMT_BGRA,
                                SWS_BILINEAR, nullptr, nullptr, nullptr);
                            if (!sws) return;
                            std::vector<uint8_t> bgra((size_t)f->width * (size_t)f->height * 4);
                            uint8_t* dstData[4] = { bgra.data(), nullptr, nullptr, nullptr };
                            int dstLinesize[4] = { f->width * 4, 0, 0, 0 };
                            sws_scale(sws, f->data, f->linesize, 0, f->height, dstData, dstLinesize);
                            sws_freeContext(sws);

                            ComPtr<CStarWicFrameDecode> wicFrame;
                            wicFrame.Attach(new (std::nothrow) CStarWicFrameDecode((UINT)f->width, (UINT)f->height, std::move(bgra)));
                            if (wicFrame) {
                                m_frames.push_back(wicFrame);
                            }
                        };

                        while (av_read_frame(fmtCtx, pkt) >= 0 && (int)m_frames.size() < MAX_FRAMES) {
                            if (pkt->stream_index == vIdx) {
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
    return ok;
}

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
    if (!DecodeMemoryBuffer(data)) return WINCODEC_ERR_COMPONENTINITIALIZEFAILURE;
    return S_OK;
}

IFACEMETHODIMP CStarWicDecoder::GetContainerFormat(GUID* pguidContainerFormat) {
    if (!pguidContainerFormat) return E_INVALIDARG;
    *pguidContainerFormat = GUID_ContainerFormatStarFFmpeg;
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
    if (ppIMetadataQueryReader) *ppIMetadataQueryReader = nullptr;
    return WINCODEC_ERR_UNSUPPORTEDOPERATION;
}

IFACEMETHODIMP CStarWicDecoder::GetPreview(IWICBitmapSource** ppIBitmapSource) {
    if (!ppIBitmapSource) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_frames.empty()) return WINCODEC_ERR_NOTINITIALIZED;
    return m_frames[0]->QueryInterface(IID_PPV_ARGS(ppIBitmapSource));
}

IFACEMETHODIMP CStarWicDecoder::GetColorContexts(UINT, IWICColorContext**, UINT* pcActualCount) {
    if (!pcActualCount) return E_INVALIDARG;
    *pcActualCount = 0;
    return S_OK;
}

IFACEMETHODIMP CStarWicDecoder::GetThumbnail(IWICBitmapSource** ppIThumbnail) {
    if (ppIThumbnail) *ppIThumbnail = nullptr;
    return WINCODEC_ERR_CODECNOTHUMBNAIL;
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
