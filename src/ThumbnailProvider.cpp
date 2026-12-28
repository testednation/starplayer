#include "ThumbnailProvider.h"
#include "WicSvgPdf.h"
#include <fstream>
#include <filesystem>
#include <type_traits>
extern "C" {
#include <libavutil/pixdesc.h>
}

template<typename T, typename U>
static inline typename std::common_type<T, U>::type min(T a, U b) { return a < b ? a : b; }
template<typename T, typename U>
static inline typename std::common_type<T, U>::type max(T a, U b) { return a > b ? a : b; }

CStarPlayerThumbnailProvider::CStarPlayerThumbnailProvider() : m_cRef(1) {
    DllAddRef();
}

CStarPlayerThumbnailProvider::~CStarPlayerThumbnailProvider() {
    DllRelease();
}

IFACEMETHODIMP CStarPlayerThumbnailProvider::QueryInterface(REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;

    if (riid == __uuidof(IUnknown) || riid == __uuidof(IThumbnailProvider)) {
        *ppv = static_cast<IThumbnailProvider*>(this);
    }
    else if (riid == __uuidof(IInitializeWithFile)) {
        *ppv = static_cast<IInitializeWithFile*>(this);
    }
    else if (riid == __uuidof(IInitializeWithItem)) {
        *ppv = static_cast<IInitializeWithItem*>(this);
    }
    else if (riid == __uuidof(IInitializeWithStream)) {
        *ppv = static_cast<IInitializeWithStream*>(this);
    }
    else {
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

IFACEMETHODIMP_(ULONG) CStarPlayerThumbnailProvider::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG) CStarPlayerThumbnailProvider::Release() {
    LONG cRef = InterlockedDecrement(&m_cRef);
    if (0 == cRef) {
        delete this;
    }
    return cRef;
}

IFACEMETHODIMP CStarPlayerThumbnailProvider::Initialize(LPCWSTR pszFilePath, DWORD grfMode) {
    if (!pszFilePath) return E_INVALIDARG;
    m_filePath = pszFilePath;
    return S_OK;
}

IFACEMETHODIMP CStarPlayerThumbnailProvider::Initialize(IShellItem *psi, DWORD grfMode) {
    if (!psi) return E_INVALIDARG;
    LPWSTR pszPath = nullptr;
    HRESULT hr = psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath);
    if (SUCCEEDED(hr) && pszPath) {
        m_filePath = pszPath;
        CoTaskMemFree(pszPath);
        return S_OK;
    }
    return hr;
}

IFACEMETHODIMP CStarPlayerThumbnailProvider::Initialize(IStream *pStream, DWORD grfMode) {
    if (!pStream) return E_INVALIDARG;
    STATSTG stat = {};
    if (SUCCEEDED(pStream->Stat(&stat, STATFLAG_DEFAULT)) && stat.pwcsName) {
        m_filePath = stat.pwcsName;
        CoTaskMemFree(stat.pwcsName);
        return S_OK;
    }
    return S_OK;
}

IFACEMETHODIMP CStarPlayerThumbnailProvider::GetThumbnail(UINT cx, HBITMAP *phbmp, WTS_ALPHATYPE *pdwAlpha) {
    if (!phbmp || !pdwAlpha || m_filePath.empty() || cx == 0) return E_INVALIDARG;
    *phbmp = NULL;
    *pdwAlpha = WTSAT_UNKNOWN;

    {   // v2.8.0 SVG/PDF/EPS thumbnails via native rasterizer
        std::ifstream in(std::filesystem::path(m_filePath), std::ios::binary);
        if (in) {
            std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (data.size() <= 64 * 1024 * 1024 &&
                (StarIsSvg(data.data(), data.size()) || StarIsSvgz(data.data(), data.size()) ||
                 StarIsPdf(data.data(), data.size()) ||
                 (data.size() >= 4 && memcmp(data.data(), "%!PS", 4) == 0))) {
                StarRasterImage img;
                bool ok = StarIsPdf(data.data(), data.size())
                    ? StarRenderPdfPage(data.data(), data.size(), 0, (int)cx, 0, img)
                    : (data.size() >= 4 && memcmp(data.data(), "%!PS", 4) == 0 && !StarIsSvg(data.data(), data.size()))
                    ? StarRenderEps(data.data(), data.size(), (int)cx, 0, img)
                    : StarRenderSvg(data.data(), data.size(), (int)cx, 0, img);
                if (ok && img.width > 0 && img.height > 0) {
                    BITMAPINFO bmi = {};
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = img.width;
                    bmi.bmiHeader.biHeight = -img.height;
                    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32;
                    bmi.bmiHeader.biCompression = BI_RGB;
                    void* pBits = nullptr; HDC hdc = GetDC(nullptr);
                    HBITMAP hBmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
                    ReleaseDC(nullptr, hdc);
                    if (hBmp && pBits) {
                        memcpy(pBits, img.bgra.data(), img.bgra.size());
                        *phbmp = hBmp; *pdwAlpha = WTSAT_ARGB;
                        return S_OK;
                    }
                    if (hBmp) DeleteObject(hBmp);
                }
                return E_FAIL;
            }
        }
    }
    std::string utf8Path = WideToUtf8(m_filePath);
    AVFormatContext* fmtCtx = nullptr;
    if (avformat_open_input(&fmtCtx, utf8Path.c_str(), nullptr, nullptr) < 0) {
        return E_FAIL;
    }

    if (avformat_find_stream_info(fmtCtx, nullptr) < 0) {
        avformat_close_input(&fmtCtx);
        return E_FAIL;
    }

    int videoStreamIdx = -1;
    bool isAttachedPic = false;
    AVCodecParameters* codecPar = nullptr;
    // Prefer embedded album cover art for audio files, else first video/image stream
    for (unsigned int i = 0; i < fmtCtx->nb_streams; i++) {
        if (fmtCtx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            if (fmtCtx->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC) {
                videoStreamIdx = i;
                codecPar = fmtCtx->streams[i]->codecpar;
                isAttachedPic = true;
                break;
            }
            if (videoStreamIdx < 0) {
                videoStreamIdx = i;
                codecPar = fmtCtx->streams[i]->codecpar;
            }
        }
    }

    if (videoStreamIdx < 0 || !codecPar) {
        avformat_close_input(&fmtCtx);
        return E_FAIL;
    }

    const AVCodec* codec = avcodec_find_decoder(codecPar->codec_id);
    if (!codec) {
        avformat_close_input(&fmtCtx);
        return E_FAIL;
    }

    AVCodecContext* codecCtx = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(codecCtx, codecPar);
    if (avcodec_open2(codecCtx, codec, nullptr) < 0) {
        avcodec_free_context(&codecCtx);
        avformat_close_input(&fmtCtx);
        return E_FAIL;
    }

    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    bool frameDecoded = false;

    if (isAttachedPic && fmtCtx->streams[videoStreamIdx]->attached_pic.size > 0) {
        // Instant embedded cover art decode for MP3/FLAC/M4A/Opus/APE/WV/DSF
        if (avcodec_send_packet(codecCtx, &fmtCtx->streams[videoStreamIdx]->attached_pic) == 0) {
            if (avcodec_receive_frame(codecCtx, frame) == 0) {
                frameDecoded = true;
            }
        }
    } else {
        // Only seek to 10% for multi-second videos; never seek still images or Camera RAW!
        bool isMultiSecondVideo = (fmtCtx->duration != AV_NOPTS_VALUE && fmtCtx->duration > AV_TIME_BASE * 2);
        if (isMultiSecondVideo) {
            int64_t seekTarget = (int64_t)(fmtCtx->duration * 0.1);
            av_seek_frame(fmtCtx, -1, seekTarget, AVSEEK_FLAG_BACKWARD);
        }

        int attempts = 0;
        while (av_read_frame(fmtCtx, packet) >= 0 && attempts < 240) {
            if (packet->stream_index == videoStreamIdx) {
                attempts++;
                if (avcodec_send_packet(codecCtx, packet) == 0) {
                    if (avcodec_receive_frame(codecCtx, frame) == 0) {
                        frameDecoded = true;
                        av_packet_unref(packet);
                        break;
                    }
                }
            }
            av_packet_unref(packet);
        }
        if (!frameDecoded) {
            avcodec_send_packet(codecCtx, nullptr);
            if (avcodec_receive_frame(codecCtx, frame) == 0) frameDecoded = true;
        }
    }

    HRESULT hr = E_FAIL;

    if (frameDecoded && frame->width > 0 && frame->height > 0) {
        int thumbW = cx;
        int thumbH = cx;
        double aspect = (double)frame->width / (double)frame->height;

        if (aspect > 1.0) {
            thumbH = (int)(cx / aspect);
        } else {
            thumbW = (int)(cx * aspect);
        }
        thumbW = max(1, thumbW);
        thumbH = max(1, thumbH);

        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = thumbW;
        bmi.bmiHeader.biHeight = -thumbH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* pBits = nullptr;
        HDC hdc = GetDC(nullptr);
        HBITMAP hBmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
        ReleaseDC(nullptr, hdc);

        if (hBmp && pBits) {
            SwsContext* sws = sws_getContext(
                frame->width, frame->height, (AVPixelFormat)frame->format,
                thumbW, thumbH, AV_PIX_FMT_BGRA,
                SWS_BICUBIC, nullptr, nullptr, nullptr);

            if (sws) {
                uint8_t* dstData[4] = { (uint8_t*)pBits, nullptr, nullptr, nullptr };
                int dstLinesize[4] = { thumbW * 4, 0, 0, 0 };

                sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dstData, dstLinesize);
                sws_freeContext(sws);

                // Preserve real alpha channel for transparent images (WebP/APNG/EXR/PSD/TGA/QOI);
                // force opaque alpha for video frames and non-alpha formats.
                const AVPixFmtDescriptor* pixDesc = av_pix_fmt_desc_get((AVPixelFormat)frame->format);
                bool hasAlpha = (pixDesc && (pixDesc->flags & AV_PIX_FMT_FLAG_ALPHA));
                if (!hasAlpha) {
                    uint32_t* pPixels = (uint32_t*)pBits;
                    int totalPixels = thumbW * thumbH;
                    for (int i = 0; i < totalPixels; i++) {
                        pPixels[i] |= 0xFF000000;
                    }
                }

                *phbmp = hBmp;
                *pdwAlpha = hasAlpha ? WTSAT_ARGB : WTSAT_RGB;
                hr = S_OK;
            } else {
                DeleteObject(hBmp);
            }
        }
    }

    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&codecCtx);
    avformat_close_input(&fmtCtx);

    return hr;
}


