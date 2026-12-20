#include "MfMediaSource.h"
#include <cstring>
extern "C" {
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
}

// ============================================================================
// Helpers
// ============================================================================
namespace {

constexpr int64_t kHnsPerSecond = 10000000LL; // 100-ns units

GUID FourccGuid(uint32_t fourcc) {
    GUID g = { fourcc, 0x0000, 0x0010,
               { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
    return g;
}
// 'abcd' as a multi-char literal is byte-reversed under GCC, so FourCCs are
// passed as strings and packed little-endian (matching MftDecoder.cpp).
GUID FourccGuid(const char (&s)[5]) {
    return FourccGuid((uint32_t)(uint8_t)s[0] | ((uint32_t)(uint8_t)s[1] << 8) |
                      ((uint32_t)(uint8_t)s[2] << 16) | ((uint32_t)(uint8_t)s[3] << 24));
}
GUID WaveTagGuid(uint16_t tag) { return FourccGuid(tag); }

// Map an FFmpeg codec to the MF subtype a decoder MFT will be matched on.
// The values deliberately mirror MftDecoder.cpp's STAR_* subtypes so the
// source pairs with StarPlayer's own decoder MFTs, and use the inbox
// MFVideoFormat_*/MFAudioFormat_* GUIDs wherever Microsoft defines one.
bool MapVideoSubtype(const AVCodecParameters* par, GUID* pSubtype) {
    switch (par->codec_id) {
    case AV_CODEC_ID_H264:       *pSubtype = MFVideoFormat_H264; return true;
    case AV_CODEC_ID_HEVC:       *pSubtype = MFVideoFormat_HEVC; return true;
    case AV_CODEC_ID_AV1:        *pSubtype = MFVideoFormat_AV1; return true;
    case AV_CODEC_ID_VP9:        *pSubtype = MFVideoFormat_VP90; return true;
    case AV_CODEC_ID_VP8:        *pSubtype = MFVideoFormat_VP80; return true;
    case AV_CODEC_ID_VP6F:       *pSubtype = FourccGuid("VP6F"); return true;
    case AV_CODEC_ID_THEORA:     *pSubtype = FourccGuid("THEO"); return true;
    case AV_CODEC_ID_MPEG2VIDEO: *pSubtype = MFVideoFormat_MPEG2; return true;
    case AV_CODEC_ID_MPEG1VIDEO: *pSubtype = MFVideoFormat_MPG1; return true;
    case AV_CODEC_ID_MPEG4:      *pSubtype = MFVideoFormat_MP4V; return true;
    case AV_CODEC_ID_MSMPEG4V3:  *pSubtype = MFVideoFormat_MP43; return true;
    case AV_CODEC_ID_WMV1:       *pSubtype = MFVideoFormat_WMV1; return true;
    case AV_CODEC_ID_WMV2:       *pSubtype = MFVideoFormat_WMV2; return true;
    case AV_CODEC_ID_WMV3:       *pSubtype = MFVideoFormat_WMV3; return true;
    case AV_CODEC_ID_VC1:        *pSubtype = MFVideoFormat_WVC1; return true;
    case AV_CODEC_ID_H263:       *pSubtype = MFVideoFormat_H263; return true;
    case AV_CODEC_ID_FLV1:       *pSubtype = FourccGuid("FLV1"); return true;
    case AV_CODEC_ID_MJPEG:      *pSubtype = MFVideoFormat_MJPG; return true;
    case AV_CODEC_ID_DNXHD:      *pSubtype = FourccGuid("AVdn"); return true;
    case AV_CODEC_ID_CFHD:       *pSubtype = FourccGuid("CFHD"); return true;
    case AV_CODEC_ID_HUFFYUV:    *pSubtype = FourccGuid("HFYU"); return true;
    case AV_CODEC_ID_FFV1:       *pSubtype = FourccGuid("FFV1"); return true;
    case AV_CODEC_ID_DVVIDEO:    *pSubtype = MFVideoFormat_DVSD; return true;
    case AV_CODEC_ID_DIRAC:      *pSubtype = FourccGuid("drac"); return true;
    case AV_CODEC_ID_JPEG2000:   *pSubtype = FourccGuid("mjp2"); return true;
    case AV_CODEC_ID_RV30:       *pSubtype = FourccGuid("RV30"); return true;
    case AV_CODEC_ID_RV40:       *pSubtype = FourccGuid("RV40"); return true;
    case AV_CODEC_ID_CINEPAK:    *pSubtype = FourccGuid("cvid"); return true;
    case AV_CODEC_ID_INDEO3:     *pSubtype = FourccGuid("IV32"); return true;
    case AV_CODEC_ID_INDEO4:     *pSubtype = FourccGuid("IV41"); return true;
    case AV_CODEC_ID_INDEO5:     *pSubtype = FourccGuid("IV50"); return true;
    case AV_CODEC_ID_BINKVIDEO:  *pSubtype = FourccGuid("BIKi"); return true;
    case AV_CODEC_ID_PRORES:
        // Preserve the flavour (apch/apcn/apcs/apco/ap4h/ap4x) from the tag.
        *pSubtype = par->codec_tag ? FourccGuid(par->codec_tag)
                                   : FourccGuid("apcn");
        return true;
    case AV_CODEC_ID_UTVIDEO:
        *pSubtype = par->codec_tag ? FourccGuid(par->codec_tag)
                                   : FourccGuid("ULY2");
        return true;
    default:
        // Anything else with a FourCC tag (incl. VVC 'vvc1' where the
        // FFmpeg headers predate AV_CODEC_ID_VVC) still gets a subtype a
        // decoder could register for; untagged unknowns are not exposed.
        if (par->codec_tag) { *pSubtype = FourccGuid(par->codec_tag); return true; }
        return false;
    }
}

bool MapAudioSubtype(const AVCodecParameters* par, GUID* pSubtype) {
    switch (par->codec_id) {
    case AV_CODEC_ID_AAC:        *pSubtype = MFAudioFormat_AAC; return true;
    case AV_CODEC_ID_MP3:        *pSubtype = MFAudioFormat_MP3; return true;
    case AV_CODEC_ID_MP2:        *pSubtype = WaveTagGuid(0x0050); return true;
    case AV_CODEC_ID_OPUS:       *pSubtype = MFAudioFormat_Opus; return true;
    case AV_CODEC_ID_FLAC:       *pSubtype = MFAudioFormat_FLAC; return true;
    case AV_CODEC_ID_VORBIS:     *pSubtype = MFAudioFormat_Vorbis; return true;
    case AV_CODEC_ID_AC3:        *pSubtype = MFAudioFormat_Dolby_AC3; return true;
    case AV_CODEC_ID_EAC3:       *pSubtype = MFAudioFormat_Dolby_DDPlus; return true;
    case AV_CODEC_ID_DTS:        *pSubtype = MFAudioFormat_DTS; return true;
    case AV_CODEC_ID_ALAC:       *pSubtype = MFAudioFormat_ALAC; return true;
    case AV_CODEC_ID_TRUEHD: {
        GUID g = { 0xeb27cec4, 0x163e, 0x4ca3,
                   { 0x8b, 0x74, 0x8e, 0x25, 0xf9, 0x1b, 0x51, 0x7e } };
        *pSubtype = g; return true;
    }
    case AV_CODEC_ID_MLP:        *pSubtype = FourccGuid("mlpa"); return true;
    case AV_CODEC_ID_WAVPACK:    *pSubtype = WaveTagGuid(0x5756); return true;
    case AV_CODEC_ID_APE:        *pSubtype = WaveTagGuid(0x4150); return true;
    case AV_CODEC_ID_TTA:        *pSubtype = WaveTagGuid(0x77A1); return true;
    case AV_CODEC_ID_MUSEPACK8:  *pSubtype = FourccGuid("MPC8"); return true;
    case AV_CODEC_ID_WMAV1:      *pSubtype = WaveTagGuid(0x0160); return true;
    case AV_CODEC_ID_WMAV2:      *pSubtype = MFAudioFormat_WMAudioV8; return true;
    case AV_CODEC_ID_WMAPRO:     *pSubtype = MFAudioFormat_WMAudioV9; return true;
    case AV_CODEC_ID_WMALOSSLESS:*pSubtype = MFAudioFormat_WMAudio_Lossless; return true;
    case AV_CODEC_ID_AMR_NB:     *pSubtype = MFAudioFormat_AMR_NB; return true;
    case AV_CODEC_ID_AMR_WB:     *pSubtype = MFAudioFormat_AMR_WB; return true;
    case AV_CODEC_ID_SPEEX:      *pSubtype = WaveTagGuid(0xA109); return true;
    case AV_CODEC_ID_ADPCM_MS:   *pSubtype = WaveTagGuid(0x0002); return true;
    case AV_CODEC_ID_ADPCM_IMA_WAV: *pSubtype = WaveTagGuid(0x0011); return true;
    case AV_CODEC_ID_PCM_ALAW:   *pSubtype = WaveTagGuid(0x0006); return true;
    case AV_CODEC_ID_PCM_MULAW:  *pSubtype = WaveTagGuid(0x0007); return true;
    case AV_CODEC_ID_GSM_MS:     *pSubtype = WaveTagGuid(0x0031); return true;
    case AV_CODEC_ID_COOK:       *pSubtype = FourccGuid("cook"); return true;
    case AV_CODEC_ID_PCM_F32LE: case AV_CODEC_ID_PCM_F32BE:
    case AV_CODEC_ID_PCM_F64LE: case AV_CODEC_ID_PCM_F64BE:
        *pSubtype = MFAudioFormat_Float; return true;
    default:
        if (par->codec_id >= AV_CODEC_ID_PCM_S16LE &&
            par->codec_id <= AV_CODEC_ID_PCM_S32BE) {
            *pSubtype = MFAudioFormat_PCM; return true;
        }
        if (par->codec_tag && par->codec_tag <= 0xFFFF) {
            *pSubtype = WaveTagGuid((uint16_t)par->codec_tag); return true;
        }
        return false;
    }
}

// Build the IMFMediaType for one AVStream. Returns E_FAIL for codecs with no
// MF subtype (caller then skips the stream).
HRESULT BuildMediaType(AVStream* avStream, IMFMediaType** ppType) {
    const AVCodecParameters* par = avStream->codecpar;
    ComPtr<IMFMediaType> mt;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;

    GUID subtype = GUID_NULL;
    if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
        if (!MapVideoSubtype(par, &subtype)) return E_FAIL;
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        mt->SetGUID(MF_MT_SUBTYPE, subtype);
        mt->SetUINT32(MF_MT_INTERLACE_MODE,
                      (par->field_order == AV_FIELD_TT ||
                       par->field_order == AV_FIELD_BB ||
                       par->field_order == AV_FIELD_TB ||
                       par->field_order == AV_FIELD_BT)
                          ? MFVideoInterlace_FieldInterleavedUpperFirst
                          : MFVideoInterlace_Progressive);
        if (par->width > 0 && par->height > 0)
            MFSetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE,
                               (UINT32)par->width, (UINT32)par->height);
        AVRational fps = avStream->avg_frame_rate;
        if (fps.num <= 0 || fps.den <= 0) fps = avStream->r_frame_rate;
        if (fps.num > 0 && fps.den > 0)
            MFSetAttributeRatio(mt.Get(), MF_MT_FRAME_RATE,
                                (UINT32)fps.num, (UINT32)fps.den);
        if (par->sample_aspect_ratio.num > 0 && par->sample_aspect_ratio.den > 0)
            MFSetAttributeRatio(mt.Get(), MF_MT_PIXEL_ASPECT_RATIO,
                                (UINT32)par->sample_aspect_ratio.num,
                                (UINT32)par->sample_aspect_ratio.den);
        else
            MFSetAttributeRatio(mt.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, FALSE);
        mt->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, FALSE);
        if (par->extradata && par->extradata_size > 0) {
            // SPS/PPS/VPS, MPEG sequence header, VP9/AV1 config, etc.
            mt->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, par->extradata,
                        (UINT32)par->extradata_size);
            mt->SetBlob(MF_MT_USER_DATA, par->extradata,
                        (UINT32)par->extradata_size);
        }
    } else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
        if (!MapAudioSubtype(par, &subtype)) return E_FAIL;
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        mt->SetGUID(MF_MT_SUBTYPE, subtype);
        int channels = par->ch_layout.nb_channels;
        if (channels > 0)
            mt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)channels);
        if (par->sample_rate > 0)
            mt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,
                          (UINT32)par->sample_rate);
        int bits = par->bits_per_raw_sample > 0 ? par->bits_per_raw_sample
                                                : par->bits_per_coded_sample;
        bool isPcm = (subtype == MFAudioFormat_PCM ||
                      subtype == MFAudioFormat_Float);
        if (bits > 0)
            mt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, (UINT32)bits);
        if (par->ch_layout.order == AV_CHANNEL_ORDER_NATIVE &&
            par->ch_layout.u.mask != 0)
            mt->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK,
                          (UINT32)par->ch_layout.u.mask);
        if (isPcm && channels > 0 && bits > 0 && par->sample_rate > 0) {
            UINT32 blockAlign = (UINT32)(channels * ((bits + 7) / 8));
            mt->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, blockAlign);
            mt->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                          (UINT32)par->sample_rate * blockAlign);
            mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        }
        if (par->extradata && par->extradata_size > 0) {
            // AudioSpecificConfig (AAC), OpusHead, FLAC STREAMINFO, etc.
            mt->SetBlob(MF_MT_USER_DATA, par->extradata,
                        (UINT32)par->extradata_size);
        }
    } else {
        return E_FAIL;
    }

    if (par->bit_rate > 0)
        mt->SetUINT32(MF_MT_AVG_BITRATE,
                      (UINT32)std::min<int64_t>(par->bit_rate, 0xFFFFFFFFLL));

    *ppType = mt.Detach();
    return S_OK;
}

int64_t RescaleToHns(int64_t ts, AVRational timeBase) {
    if (ts == AV_NOPTS_VALUE) return AV_NOPTS_VALUE;
    return av_rescale_q(ts, timeBase, AVRational{1, (int)kHnsPerSecond});
}

// ---- IMFByteStream -> AVIOContext bridge ----------------------------------
struct ByteStreamAvio {
    ComPtr<IMFByteStream> stream;
    QWORD length = 0;
    bool lengthKnown = false;
};

int AvioRead(void* opaque, uint8_t* buf, int bufSize) {
    auto* ctx = static_cast<ByteStreamAvio*>(opaque);
    ULONG read = 0;
    HRESULT hr = ctx->stream->Read(buf, (ULONG)bufSize, &read);
    if (FAILED(hr)) return AVERROR(EIO);
    if (read == 0) return AVERROR_EOF;
    return (int)read;
}

int64_t AvioSeek(void* opaque, int64_t offset, int whence) {
    auto* ctx = static_cast<ByteStreamAvio*>(opaque);
    if (whence == AVSEEK_SIZE) {
        if (!ctx->lengthKnown) {
            QWORD len = 0;
            if (FAILED(ctx->stream->GetLength(&len))) return AVERROR(ENOSYS);
            ctx->length = len;
            ctx->lengthKnown = true;
        }
        return (int64_t)ctx->length;
    }
    QWORD current = 0;
    ctx->stream->GetCurrentPosition(&current);
    int64_t target;
    switch (whence & ~(AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_BYTE)) {
    case SEEK_SET: target = offset; break;
    case SEEK_CUR: target = (int64_t)current + offset; break;
    case SEEK_END: {
        QWORD len = 0;
        if (FAILED(ctx->stream->GetLength(&len))) return AVERROR(ENOSYS);
        target = (int64_t)len + offset;
        break;
    }
    default: return AVERROR(EINVAL);
    }
    if (target < 0) return AVERROR(EINVAL);
    if (FAILED(ctx->stream->SetCurrentPosition((QWORD)target)))
        return AVERROR(EIO);
    return target;
}

// Wrap a synchronously-created source (or an error) in an async result and
// invoke the callback, per the handlers' contract.
HRESULT CompleteCreateObject(IMFMediaSource* pSource, HRESULT hrCreate,
                             IMFAsyncCallback* pCallback, IUnknown* punkState,
                             IUnknown** ppCancelCookie) {
    if (ppCancelCookie) *ppCancelCookie = nullptr; // nothing in flight
    ComPtr<IMFAsyncResult> result;
    HRESULT hr = MFCreateAsyncResult(pSource, pCallback, punkState, &result);
    if (FAILED(hr)) return hr;
    result->SetStatus(hrCreate);
    return MFInvokeCallback(result.Get());
}

HRESULT EndCreateObjectCommon(IMFAsyncResult* pResult,
                              MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) {
    if (!pResult || !pObjectType || !ppObject) return E_POINTER;
    *ppObject = nullptr;
    *pObjectType = MF_OBJECT_INVALID;
    HRESULT hr = pResult->GetStatus();
    if (FAILED(hr)) return hr;
    hr = pResult->GetObject(ppObject);
    if (SUCCEEDED(hr)) *pObjectType = MF_OBJECT_MEDIASOURCE;
    return hr;
}

} // namespace

// ============================================================================
// CStarMediaStream
// ============================================================================
CStarMediaStream::CStarMediaStream(CStarMediaSource* pSource, int streamIndex,
                                   IMFStreamDescriptor* pDescriptor)
    : m_cRef(1), m_source(pSource), m_descriptor(pDescriptor),
      m_streamIndex(streamIndex), m_selected(false), m_eosSent(false),
      m_discontinuity(true) {
    MFCreateMediaEventQueue(&m_eventQueue);
    DllAddRef();
}

CStarMediaStream::~CStarMediaStream() {
    if (m_eventQueue) m_eventQueue->Shutdown();
    DllRelease();
}

void CStarMediaStream::ShutdownStream() {
    // Called by the source under its lock; breaks the source<->stream cycle.
    m_pendingRequests.clear();
    if (m_eventQueue) m_eventQueue->Shutdown();
    m_source.Reset();
}

IFACEMETHODIMP CStarMediaStream::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaStream) ||
        riid == __uuidof(IMFMediaEventGenerator)) {
        *ppv = static_cast<IMFMediaStream*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}
IFACEMETHODIMP_(ULONG) CStarMediaStream::AddRef() {
    return InterlockedIncrement(&m_cRef);
}
IFACEMETHODIMP_(ULONG) CStarMediaStream::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarMediaStream::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->GetEvent(dwFlags, ppEvent);
}
IFACEMETHODIMP CStarMediaStream::BeginGetEvent(IMFAsyncCallback* pCallback,
                                               IUnknown* punkState) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->BeginGetEvent(pCallback, punkState);
}
IFACEMETHODIMP CStarMediaStream::EndGetEvent(IMFAsyncResult* pResult,
                                             IMFMediaEvent** ppEvent) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->EndGetEvent(pResult, ppEvent);
}
IFACEMETHODIMP CStarMediaStream::QueueEvent(MediaEventType met,
                                            REFGUID guidExtendedType,
                                            HRESULT hrStatus,
                                            const PROPVARIANT* pvValue) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->QueueEventParamVar(met, guidExtendedType, hrStatus,
                                            pvValue);
}

IFACEMETHODIMP CStarMediaStream::GetMediaSource(IMFMediaSource** ppMediaSource) {
    if (!ppMediaSource) return E_POINTER;
    *ppMediaSource = nullptr;
    if (!m_source) return MF_E_SHUTDOWN;
    *ppMediaSource = static_cast<IMFMediaSource*>(m_source.Get());
    (*ppMediaSource)->AddRef();
    return S_OK;
}

IFACEMETHODIMP CStarMediaStream::GetStreamDescriptor(
    IMFStreamDescriptor** ppStreamDescriptor) {
    if (!ppStreamDescriptor) return E_POINTER;
    *ppStreamDescriptor = m_descriptor.Get();
    if (*ppStreamDescriptor) (*ppStreamDescriptor)->AddRef();
    return *ppStreamDescriptor ? S_OK : MF_E_SHUTDOWN;
}

IFACEMETHODIMP CStarMediaStream::RequestSample(IUnknown* pToken) {
    ComPtr<CStarMediaSource> source = m_source;
    if (!source) return MF_E_SHUTDOWN;
    std::lock_guard<std::mutex> lock(source->m_lock);
    if (source->m_state == CStarMediaSource::State::Shutdown)
        return MF_E_SHUTDOWN;
    if (!m_selected) return MF_E_INVALIDREQUEST;
    if (source->m_state == CStarMediaSource::State::Stopped)
        return MF_E_INVALIDREQUEST;
    m_pendingRequests.push_back(pToken);
    if (source->m_state == CStarMediaSource::State::Paused)
        return S_OK; // delivered on resume (Start with VT_EMPTY)
    return source->DeliverSamplesLocked(this);
}

// ============================================================================
// CStarMediaSource -- construction / open
// ============================================================================
CStarMediaSource::CStarMediaSource()
    : m_cRef(1), m_state(State::Stopped), m_startedOnce(false), m_eof(false),
      m_sourceEosSent(false), m_rate(1.0f), m_thin(FALSE), m_fmtCtx(nullptr),
      m_avioCtx(nullptr), m_avioBuffer(nullptr), m_duration100ns(-1),
      m_seekable(false) {
    MFCreateMediaEventQueue(&m_eventQueue);
    DllAddRef();
}

CStarMediaSource::~CStarMediaSource() {
    Shutdown();
    DllRelease();
}

HRESULT CStarMediaSource::CreateFromByteStream(IMFByteStream* pByteStream,
                                               LPCWSTR /*pwszURL*/,
                                               IMFMediaSource** ppSource) {
    if (!pByteStream || !ppSource) return E_POINTER;
    *ppSource = nullptr;

    ComPtr<CStarMediaSource> source(new CStarMediaSource());
    source->m_byteStream = pByteStream;

    auto* avioOpaque = new ByteStreamAvio();
    avioOpaque->stream = pByteStream;
    const int kAvioBufferSize = 64 * 1024;
    source->m_avioBuffer = (uint8_t*)av_malloc(kAvioBufferSize);
    if (!source->m_avioBuffer) { delete avioOpaque; return E_OUTOFMEMORY; }
    source->m_avioCtx = avio_alloc_context(source->m_avioBuffer,
                                           kAvioBufferSize, 0, avioOpaque,
                                           &AvioRead, nullptr, &AvioSeek);
    if (!source->m_avioCtx) {
        av_freep(&source->m_avioBuffer);
        delete avioOpaque;
        return E_OUTOFMEMORY;
    }
    // avio_alloc_context takes ownership of the buffer.
    source->m_avioBuffer = nullptr;

    DWORD caps = 0;
    if (SUCCEEDED(pByteStream->GetCapabilities(&caps)) &&
        (caps & MFBYTESTREAM_IS_SEEKABLE))
        source->m_avioCtx->seekable = AVIO_SEEKABLE_NORMAL;

    source->m_fmtCtx = avformat_alloc_context();
    if (!source->m_fmtCtx) return E_OUTOFMEMORY;
    // CUSTOM_IO: we own the AVIOContext; avformat must not free it.
    source->m_fmtCtx->flags |= AVFMT_FLAG_CUSTOM_IO;
    source->m_fmtCtx->pb = source->m_avioCtx;
    // Probe from the byte stream itself; no filename hint is trusted.
    if (avformat_open_input(&source->m_fmtCtx, nullptr, nullptr, nullptr) < 0)
        return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;

    HRESULT hr = source->InitCommon();
    if (FAILED(hr)) return hr;
    *ppSource = static_cast<IMFMediaSource*>(source.Detach());
    return S_OK;
}

HRESULT CStarMediaSource::CreateFromURL(LPCWSTR pwszURL,
                                        IMFMediaSource** ppSource) {
    if (!pwszURL || !ppSource) return E_POINTER;
    *ppSource = nullptr;
    std::string url = WideToUtf8(pwszURL);

    // Accept the schemes the scheme handler is registered for, plus plain
    // paths. Anything else is rejected here rather than handed to FFmpeg
    // (which would happily open e.g. concat:/subfile: pseudo-protocols).
    static const char* kSchemes[] = { "http://", "https://", "rtsp://",
                                      "rtmp://", "rtmps://", "file://" };
    bool hasScheme = url.find("://") != std::string::npos;
    if (hasScheme) {
        bool ok = false;
        for (const char* s : kSchemes)
            if (url.compare(0, strlen(s), s) == 0) { ok = true; break; }
        // HLS/DASH arrive as http(s) URLs (.m3u8/.mpd); bare hls:/dash:
        // pseudo-schemes are rewritten to https below is not possible, so
        // reject unknown schemes cleanly.
        if (!ok) return MF_E_UNSUPPORTED_SCHEME;
    }
    if (url.compare(0, 7, "file://") == 0) {
        url = url.substr(7);
        // file:///C:/path -> C:/path ; file://host/path is left to FFmpeg.
        if (url.size() > 2 && url[0] == '/' && url[2] == ':')
            url = url.substr(1);
    }

    ComPtr<CStarMediaSource> source(new CStarMediaSource());
    AVDictionary* options = nullptr;
    // Network inputs: bound the open so a dead server cannot hang the
    // resolver forever (10 s), and let RTSP use TCP (UDP is lossy/blocked).
    av_dict_set(&options, "rw_timeout", "10000000", 0);
    av_dict_set(&options, "rtsp_transport", "tcp", 0);
    av_dict_set(&options, "user_agent", "StarPlayer/2.6.1", 0);
    int ret = avformat_open_input(&source->m_fmtCtx, url.c_str(), nullptr,
                                  &options);
    av_dict_free(&options);
    if (ret < 0) return MF_E_UNSUPPORTED_SCHEME;

    HRESULT hr = source->InitCommon();
    if (FAILED(hr)) return hr;
    *ppSource = static_cast<IMFMediaSource*>(source.Detach());
    return S_OK;
}

HRESULT CStarMediaSource::InitCommon() {
    if (avformat_find_stream_info(m_fmtCtx, nullptr) < 0)
        return MF_E_UNSUPPORTED_FORMAT;

    m_packetQueues.assign(m_fmtCtx->nb_streams, {});
    m_seekable = (m_fmtCtx->pb && (m_fmtCtx->pb->seekable & AVIO_SEEKABLE_NORMAL)) ||
                 (m_fmtCtx->iformat &&
                  (m_fmtCtx->iformat->flags & AVFMT_SEEK_TO_PTS));
    if (m_fmtCtx->duration != AV_NOPTS_VALUE && m_fmtCtx->duration > 0)
        m_duration100ns = av_rescale_q(m_fmtCtx->duration, AV_TIME_BASE_Q,
                                       AVRational{1, (int)kHnsPerSecond});

    for (unsigned i = 0; i < m_fmtCtx->nb_streams; ++i) {
        AVStream* avStream = m_fmtCtx->streams[i];
        AVMediaType type = avStream->codecpar->codec_type;
        // Video + audio only; subtitles/data/attachments are skipped (see
        // header comment).
        if (type != AVMEDIA_TYPE_VIDEO && type != AVMEDIA_TYPE_AUDIO) continue;
        ComPtr<IMFStreamDescriptor> desc;
        if (FAILED(BuildStreamDescriptor(avStream, &desc))) continue;
        auto* stream = new CStarMediaStream(this, (int)i, desc.Get());
        m_streams.push_back(stream); // owns the initial ref
    }
    if (m_streams.empty()) return MF_E_UNSUPPORTED_FORMAT;
    return S_OK;
}

HRESULT CStarMediaSource::BuildStreamDescriptor(AVStream* avStream,
                                                IMFStreamDescriptor** ppDesc) {
    ComPtr<IMFMediaType> mt;
    HRESULT hr = BuildMediaType(avStream, &mt);
    if (FAILED(hr)) return hr;

    IMFMediaType* types[] = { mt.Get() };
    ComPtr<IMFStreamDescriptor> desc;
    // Stream identifier == AVStream index, so Start() can map the caller's
    // presentation descriptor back to streams without a side table.
    hr = MFCreateStreamDescriptor((DWORD)avStream->index, 1, types, &desc);
    if (FAILED(hr)) return hr;

    if (avStream->metadata) {
        AVDictionaryEntry* e = nullptr;
        if ((e = av_dict_get(avStream->metadata, "title", nullptr, 0)) &&
            e->value && e->value[0])
            desc->SetString(MF_SD_STREAM_NAME, Utf8ToWide(e->value).c_str());
        if ((e = av_dict_get(avStream->metadata, "language", nullptr, 0)) &&
            e->value && e->value[0] &&
            strcmp(e->value, "und") != 0)
            desc->SetString(MF_SD_LANGUAGE, Utf8ToWide(e->value).c_str());
    }
    *ppDesc = desc.Detach();
    return S_OK;
}

CStarMediaStream* CStarMediaSource::FindStreamLocked(int streamIndex) {
    for (auto* s : m_streams)
        if (s->m_streamIndex == streamIndex) return s;
    return nullptr;
}

void CStarMediaSource::FlushQueuesLocked() {
    for (auto& q : m_packetQueues) {
        for (AVPacket* pkt : q) av_packet_free(&pkt);
        q.clear();
    }
}

void CStarMediaSource::CloseInputLocked() {
    FlushQueuesLocked();
    if (m_fmtCtx) {
        // Detach our AVIO first: avformat_close_input would otherwise free
        // the AVIOContext (and buffer) that we own and must release in order.
        if (m_avioCtx && m_fmtCtx->pb == m_avioCtx) m_fmtCtx->pb = nullptr;
        avformat_close_input(&m_fmtCtx);
    }
    if (m_avioCtx) {
        auto* opaque = static_cast<ByteStreamAvio*>(m_avioCtx->opaque);
        av_freep(&m_avioCtx->buffer);
        avio_context_free(&m_avioCtx);
        delete opaque;
    }
    av_freep(&m_avioBuffer);
    m_byteStream.Reset();
}

// ============================================================================
// CStarMediaSource -- IUnknown / events / characteristics / descriptor
// ============================================================================
IFACEMETHODIMP CStarMediaSource::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaSource) ||
        riid == __uuidof(IMFMediaEventGenerator)) {
        *ppv = static_cast<IMFMediaSource*>(this);
    } else if (riid == __uuidof(IMFRateControl)) {
        *ppv = static_cast<IMFRateControl*>(this);
    } else {
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}
IFACEMETHODIMP_(ULONG) CStarMediaSource::AddRef() {
    return InterlockedIncrement(&m_cRef);
}
IFACEMETHODIMP_(ULONG) CStarMediaSource::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarMediaSource::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->GetEvent(dwFlags, ppEvent);
}
IFACEMETHODIMP CStarMediaSource::BeginGetEvent(IMFAsyncCallback* pCallback,
                                               IUnknown* punkState) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->BeginGetEvent(pCallback, punkState);
}
IFACEMETHODIMP CStarMediaSource::EndGetEvent(IMFAsyncResult* pResult,
                                             IMFMediaEvent** ppEvent) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->EndGetEvent(pResult, ppEvent);
}
IFACEMETHODIMP CStarMediaSource::QueueEvent(MediaEventType met,
                                            REFGUID guidExtendedType,
                                            HRESULT hrStatus,
                                            const PROPVARIANT* pvValue) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->QueueEventParamVar(met, guidExtendedType, hrStatus,
                                            pvValue);
}

HRESULT CStarMediaSource::QueueSourceEventLocked(MediaEventType met,
                                                 const PROPVARIANT* pvValue) {
    if (!m_eventQueue) return MF_E_SHUTDOWN;
    return m_eventQueue->QueueEventParamVar(met, GUID_NULL, S_OK, pvValue);
}

IFACEMETHODIMP CStarMediaSource::GetCharacteristics(DWORD* pdwCharacteristics) {
    if (!pdwCharacteristics) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
    DWORD caps = MFMEDIASOURCE_CAN_PAUSE;
    if (m_seekable && m_duration100ns >= 0)
        caps |= MFMEDIASOURCE_CAN_SEEK;
    else if (m_duration100ns < 0)
        caps |= MFMEDIASOURCE_IS_LIVE;
    *pdwCharacteristics = caps;
    return S_OK;
}

IFACEMETHODIMP CStarMediaSource::CreatePresentationDescriptor(
    IMFPresentationDescriptor** ppPresentationDescriptor) {
    if (!ppPresentationDescriptor) return E_POINTER;
    *ppPresentationDescriptor = nullptr;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;

    std::vector<IMFStreamDescriptor*> descs;
    descs.reserve(m_streams.size());
    for (auto* s : m_streams) descs.push_back(s->m_descriptor.Get());

    ComPtr<IMFPresentationDescriptor> pd;
    HRESULT hr = MFCreatePresentationDescriptor((DWORD)descs.size(),
                                                descs.data(), &pd);
    if (FAILED(hr)) return hr;

    // Select the first video and first audio stream by default.
    bool haveVideo = false, haveAudio = false;
    for (DWORD i = 0; i < descs.size(); ++i) {
        GUID major = GUID_NULL;
        ComPtr<IMFMediaTypeHandler> handler;
        ComPtr<IMFMediaType> mt;
        if (SUCCEEDED(descs[i]->GetMediaTypeHandler(&handler)) &&
            SUCCEEDED(handler->GetCurrentMediaType(&mt)))
            mt->GetGUID(MF_MT_MAJOR_TYPE, &major);
        bool select = (major == MFMediaType_Video && !haveVideo) ||
                      (major == MFMediaType_Audio && !haveAudio);
        if (major == MFMediaType_Video) haveVideo = true;
        if (major == MFMediaType_Audio) haveAudio = true;
        if (select) pd->SelectStream(i);
        else pd->DeselectStream(i);
    }
    if (m_duration100ns >= 0)
        pd->SetUINT64(MF_PD_DURATION, (UINT64)m_duration100ns);

    *ppPresentationDescriptor = pd.Detach();
    return S_OK;
}

// ============================================================================
// CStarMediaSource -- Start / Pause / Stop / Shutdown / rate
// ============================================================================
IFACEMETHODIMP CStarMediaSource::Start(
    IMFPresentationDescriptor* pPresentationDescriptor,
    const GUID* pguidTimeFormat, const PROPVARIANT* pvarStartPosition) {
    if (!pPresentationDescriptor) return E_POINTER;
    if (pguidTimeFormat && *pguidTimeFormat != GUID_NULL)
        return MF_E_UNSUPPORTED_TIME_FORMAT; // only 100-ns time is supported

    std::lock_guard<std::mutex> lock(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;

    // Which streams did the caller select?
    DWORD count = 0;
    HRESULT hr = pPresentationDescriptor->GetStreamDescriptorCount(&count);
    if (FAILED(hr)) return hr;
    std::vector<CStarMediaStream*> selected;
    for (auto* s : m_streams) s->m_selected = false;
    for (DWORD i = 0; i < count; ++i) {
        BOOL isSelected = FALSE;
        ComPtr<IMFStreamDescriptor> desc;
        if (FAILED(pPresentationDescriptor->GetStreamDescriptorByIndex(
                i, &isSelected, &desc)))
            continue;
        DWORD id = 0;
        if (FAILED(desc->GetStreamIdentifier(&id))) continue;
        CStarMediaStream* stream = FindStreamLocked((int)id);
        if (stream && isSelected) {
            stream->m_selected = true;
            selected.push_back(stream);
        }
    }
    if (selected.empty()) return MF_E_INVALIDREQUEST;

    // Position: VT_I8 = seek to that 100-ns time; VT_EMPTY = resume/current
    // (from pause) or the beginning (first start / after stop).
    bool seek = false;
    int64_t startHns = 0;
    if (pvarStartPosition && pvarStartPosition->vt == VT_I8) {
        seek = true;
        startHns = pvarStartPosition->hVal.QuadPart;
    } else if (!m_startedOnce || m_state == State::Stopped) {
        seek = true;
        startHns = 0;
    }
    if (seek) {
        FlushQueuesLocked();
        for (auto* s : m_streams) {
            s->m_pendingRequests.clear();
            s->m_eosSent = false;
            s->m_discontinuity = true;
        }
        m_eof = false;
        m_sourceEosSent = false;
        if (m_fmtCtx) {
            int64_t startUs = av_rescale_q(startHns,
                                           AVRational{1, (int)kHnsPerSecond},
                                           AV_TIME_BASE_Q);
            if (m_fmtCtx->start_time != AV_NOPTS_VALUE)
                startUs += m_fmtCtx->start_time;
            // Best effort: some inputs (live, pipe) cannot seek; playback
            // then simply continues from wherever the demuxer is.
            av_seek_frame(m_fmtCtx, -1, startUs, AVSEEK_FLAG_BACKWARD);
        }
    }

    m_state = State::Started;

    // MENewStream the first time a stream is presented, MEUpdatedStream on
    // later starts; the event value is the IMFMediaStream itself.
    for (auto* s : selected) {
        if (m_eventQueue)
            m_eventQueue->QueueEventParamUnk(
                m_startedOnce ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK,
                static_cast<IMFMediaStream*>(s));
    }
    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_I8;
    var.hVal.QuadPart = seek ? startHns : 0;
    QueueSourceEventLocked(MESourceStarted, seek ? &var : nullptr);
    for (auto* s : selected)
        s->QueueEvent(MEStreamStarted, GUID_NULL, S_OK, seek ? &var : nullptr);
    PropVariantClear(&var);
    m_startedOnce = true;

    // Satisfy any RequestSample calls queued while paused.
    for (auto* s : selected)
        if (!s->m_pendingRequests.empty()) DeliverSamplesLocked(s);
    return S_OK;
}

IFACEMETHODIMP CStarMediaSource::Pause() {
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
    if (m_state != State::Started) return MF_E_INVALID_STATE_TRANSITION;
    m_state = State::Paused;
    QueueSourceEventLocked(MESourcePaused, nullptr);
    for (auto* s : m_streams)
        if (s->m_selected)
            s->QueueEvent(MEStreamPaused, GUID_NULL, S_OK, nullptr);
    return S_OK;
}

IFACEMETHODIMP CStarMediaSource::Stop() {
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
    m_state = State::Stopped;
    FlushQueuesLocked();
    for (auto* s : m_streams) {
        s->m_pendingRequests.clear();
        s->m_eosSent = false;
        s->m_discontinuity = true;
    }
    m_eof = false;
    m_sourceEosSent = false;
    if (m_fmtCtx) {
        int64_t startUs = (m_fmtCtx->start_time != AV_NOPTS_VALUE)
                              ? m_fmtCtx->start_time : 0;
        av_seek_frame(m_fmtCtx, -1, startUs, AVSEEK_FLAG_BACKWARD);
    }
    QueueSourceEventLocked(MESourceStopped, nullptr);
    for (auto* s : m_streams)
        if (s->m_selected)
            s->QueueEvent(MEStreamStopped, GUID_NULL, S_OK, nullptr);
    return S_OK;
}

IFACEMETHODIMP CStarMediaSource::Shutdown() {
    std::vector<CStarMediaStream*> streams;
    {
        std::lock_guard<std::mutex> lock(m_lock);
        if (m_state == State::Shutdown) return S_OK;
        m_state = State::Shutdown;
        streams.swap(m_streams);
        for (auto* s : streams) s->ShutdownStream();
        CloseInputLocked();
    }
    if (m_eventQueue) m_eventQueue->Shutdown();
    for (auto* s : streams) s->Release();
    return S_OK;
}

IFACEMETHODIMP CStarMediaSource::SetRate(BOOL fThin, float flRate) {
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
    if (flRate < 0.0f) return MF_E_UNSUPPORTED_RATE; // no reverse playback
    m_thin = fThin;
    m_rate = flRate;
    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_R4;
    var.fltVal = flRate;
    QueueSourceEventLocked(MESourceRateChanged, &var);
    PropVariantClear(&var);
    return S_OK;
}

IFACEMETHODIMP CStarMediaSource::GetRate(BOOL* pfThin, float* pflRate) {
    if (!pflRate) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (pfThin) *pfThin = m_thin;
    *pflRate = m_rate;
    return S_OK;
}

// ============================================================================
// CStarMediaSource -- sample delivery (compressed packets, on demand)
// ============================================================================
HRESULT CStarMediaSource::QueueSampleLocked(CStarMediaStream* pStream,
                                            AVPacket* pkt, IUnknown* pToken) {
    AVStream* avStream = m_fmtCtx->streams[pStream->m_streamIndex];

    ComPtr<IMFSample> sample;
    HRESULT hr = MFCreateSample(&sample);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaBuffer> buffer;
    hr = MFCreateMemoryBuffer((DWORD)std::max(pkt->size, 1), &buffer);
    if (FAILED(hr)) return hr;
    BYTE* pData = nullptr;
    DWORD maxLen = 0;
    hr = buffer->Lock(&pData, &maxLen, nullptr);
    if (FAILED(hr)) return hr;
    if (pkt->size > 0) memcpy(pData, pkt->data, (size_t)pkt->size);
    buffer->Unlock();
    buffer->SetCurrentLength((DWORD)std::max(pkt->size, 0));
    sample->AddBuffer(buffer.Get());

    // Presentation time: prefer PTS, fall back to DTS. Subtract the
    // container start time so the presentation starts near zero.
    int64_t ts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
    int64_t startOffset = 0;
    if (avStream->start_time != AV_NOPTS_VALUE)
        startOffset = RescaleToHns(avStream->start_time, avStream->time_base);
    else if (m_fmtCtx->start_time != AV_NOPTS_VALUE)
        startOffset = av_rescale_q(m_fmtCtx->start_time, AV_TIME_BASE_Q,
                                   AVRational{1, (int)kHnsPerSecond});
    int64_t ptsHns = RescaleToHns(ts, avStream->time_base);
    if (ptsHns != AV_NOPTS_VALUE) {
        ptsHns -= startOffset;
        if (ptsHns < 0) ptsHns = 0;
        sample->SetSampleTime(ptsHns);
    }
    if (pkt->duration > 0) {
        int64_t durHns = RescaleToHns(pkt->duration, avStream->time_base);
        if (durHns > 0) sample->SetSampleDuration(durHns);
    }
    if (pkt->flags & AV_PKT_FLAG_KEY)
        sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    if (pStream->m_discontinuity) {
        sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
        pStream->m_discontinuity = false;
    }
    if (pToken)
        sample->SetUnknown(MFSampleExtension_Token, pToken);

    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_UNKNOWN;
    var.punkVal = sample.Get();
    var.punkVal->AddRef();
    hr = pStream->QueueEvent(MEMediaSample, GUID_NULL, S_OK, &var);
    PropVariantClear(&var);
    return hr;
}

void CStarMediaSource::CheckEndOfPresentationLocked() {
    if (m_sourceEosSent) return;
    for (auto* s : m_streams)
        if (s->m_selected && !s->m_eosSent) return;
    m_sourceEosSent = true;
    QueueSourceEventLocked(MEEndOfStream, nullptr);
    QueueSourceEventLocked(MEEndOfPresentation, nullptr);
}

HRESULT CStarMediaSource::DeliverSamplesLocked(CStarMediaStream* pStream) {
    // Serve every queued RequestSample for this stream. Reading is done
    // here, on the caller's thread, under the source lock; packets for the
    // other selected stream are queued for its next RequestSample.
    while (!pStream->m_pendingRequests.empty()) {
        ComPtr<IUnknown> token = pStream->m_pendingRequests.front();

        AVPacket* pkt = nullptr;
        auto& myQueue = m_packetQueues[pStream->m_streamIndex];
        if (!myQueue.empty()) {
            pkt = myQueue.front();
            myQueue.pop_front();
        } else if (!m_eof) {
            // Demux until a packet for this stream (or EOF) turns up.
            while (!pkt) {
                AVPacket* read = av_packet_alloc();
                if (!read) return E_OUTOFMEMORY;
                int ret = av_read_frame(m_fmtCtx, read);
                if (ret < 0) {
                    av_packet_free(&read);
                    m_eof = true;
                    break;
                }
                CStarMediaStream* owner = FindStreamLocked(read->stream_index);
                if (!owner || !owner->m_selected) {
                    av_packet_free(&read); // unselected / subtitle / data
                    continue;
                }
                if (read->stream_index == pStream->m_streamIndex) {
                    pkt = read;
                } else {
                    // Bound the other stream's backlog: if the pipeline
                    // stops requesting it, drop oldest rather than grow
                    // without limit (it will resync at a clean point).
                    auto& q = m_packetQueues[read->stream_index];
                    if (q.size() >= 1024) {
                        AVPacket* drop = q.front();
                        q.pop_front();
                        av_packet_free(&drop);
                        owner->m_discontinuity = true;
                    }
                    q.push_back(read);
                }
            }
        }

        pStream->m_pendingRequests.pop_front();
        if (!pkt) {
            // EOF for this stream.
            if (!pStream->m_eosSent) {
                pStream->m_eosSent = true;
                pStream->QueueEvent(MEEndOfStream, GUID_NULL, S_OK, nullptr);
            }
            CheckEndOfPresentationLocked();
            // Remaining requests also get EOS immediately (no samples left).
            pStream->m_pendingRequests.clear();
            return S_OK;
        }
        HRESULT hr = QueueSampleLocked(pStream, pkt, token.Get());
        av_packet_free(&pkt);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

// ============================================================================
// Handlers (synchronous creation, callback via MFInvokeCallback)
// ============================================================================
CStarByteStreamHandler::CStarByteStreamHandler() : m_cRef(1) { DllAddRef(); }
CStarByteStreamHandler::~CStarByteStreamHandler() { DllRelease(); }

IFACEMETHODIMP CStarByteStreamHandler::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFByteStreamHandler)) {
        *ppv = static_cast<IMFByteStreamHandler*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}
IFACEMETHODIMP_(ULONG) CStarByteStreamHandler::AddRef() {
    return InterlockedIncrement(&m_cRef);
}
IFACEMETHODIMP_(ULONG) CStarByteStreamHandler::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarByteStreamHandler::BeginCreateObject(
    IMFByteStream* pByteStream, LPCWSTR pwszURL, DWORD /*dwFlags*/,
    IPropertyStore* /*pProps*/, IUnknown** ppCancelCookie,
    IMFAsyncCallback* pCallback, IUnknown* punkState) {
    if (!pByteStream || !pCallback) return E_POINTER;
    ComPtr<IMFMediaSource> source;
    HRESULT hr = CStarMediaSource::CreateFromByteStream(pByteStream, pwszURL,
                                                        &source);
    return CompleteCreateObject(source.Get(), hr, pCallback, punkState,
                                ppCancelCookie);
}

IFACEMETHODIMP CStarByteStreamHandler::EndCreateObject(
    IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) {
    return EndCreateObjectCommon(pResult, pObjectType, ppObject);
}

IFACEMETHODIMP CStarByteStreamHandler::CancelObjectCreation(
    IUnknown* /*pCancelCookie*/) {
    return S_OK; // creation is synchronous; nothing is ever in flight
}

IFACEMETHODIMP CStarByteStreamHandler::GetMaxNumberOfBytesRequiredForResolution(
    QWORD* pqwBytes) {
    if (!pqwBytes) return E_POINTER;
    // FFmpeg probing may scan up to its analyze duration; 1 MiB is a safe
    // upper bound to advertise to the resolver (0 would mean "unknown").
    *pqwBytes = 1024 * 1024;
    return S_OK;
}

CStarSchemeHandler::CStarSchemeHandler() : m_cRef(1) { DllAddRef(); }
CStarSchemeHandler::~CStarSchemeHandler() { DllRelease(); }

IFACEMETHODIMP CStarSchemeHandler::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFSchemeHandler)) {
        *ppv = static_cast<IMFSchemeHandler*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}
IFACEMETHODIMP_(ULONG) CStarSchemeHandler::AddRef() {
    return InterlockedIncrement(&m_cRef);
}
IFACEMETHODIMP_(ULONG) CStarSchemeHandler::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarSchemeHandler::BeginCreateObject(
    LPCWSTR pwszURL, DWORD /*dwFlags*/, IPropertyStore* /*pProps*/,
    IUnknown** ppCancelCookie, IMFAsyncCallback* pCallback,
    IUnknown* punkState) {
    if (!pwszURL || !pCallback) return E_POINTER;
    ComPtr<IMFMediaSource> source;
    HRESULT hr = CStarMediaSource::CreateFromURL(pwszURL, &source);
    return CompleteCreateObject(source.Get(), hr, pCallback, punkState,
                                ppCancelCookie);
}

IFACEMETHODIMP CStarSchemeHandler::EndCreateObject(
    IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) {
    return EndCreateObjectCommon(pResult, pObjectType, ppObject);
}

IFACEMETHODIMP CStarSchemeHandler::CancelObjectCreation(
    IUnknown* /*pCancelCookie*/) {
    return S_OK; // creation is synchronous; nothing is ever in flight
}
