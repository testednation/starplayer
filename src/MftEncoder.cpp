#include "MftEncoder.h"
#include <cstring>
extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>
}

// ============================================================================
// Helpers
// ============================================================================
namespace {

constexpr int64_t kHnsPerSecond = 10000000LL;

// First encoder that exists for a codec, preferring the usual external
// encoders over FFmpeg's native ones. The *_mf encoders (FFmpeg wrapping
// Media Foundation itself) are never used: an MFT must not recurse into MF.
const AVCodec* FindEncoderFor(AVCodecID codecId, const char* const* names,
                              size_t nameCount) {
    for (size_t i = 0; i < nameCount; ++i) {
        const AVCodec* codec = avcodec_find_encoder_by_name(names[i]);
        if (codec) return codec;
    }
    const AVCodec* codec = avcodec_find_encoder(codecId);
    if (codec && codec->name) {
        size_t len = strlen(codec->name);
        if (len > 3 && strcmp(codec->name + len - 3, "_mf") == 0)
            return nullptr;
    }
    return codec;
}

// Pick a pixel/sample format the encoder accepts, preferring `preferred`.
AVPixelFormat PickPixFmt(const AVCodec* codec, AVPixelFormat preferred) {
    const void* configs = nullptr;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT,
                                     0, &configs, nullptr) < 0 || !configs)
        return preferred; // NULL list means "anything"
    const AVPixelFormat* fmts = static_cast<const AVPixelFormat*>(configs);
    AVPixelFormat first = AV_PIX_FMT_NONE;
    for (int i = 0; fmts[i] != AV_PIX_FMT_NONE; ++i) {
        if (first == AV_PIX_FMT_NONE) first = fmts[i];
        if (fmts[i] == preferred) return preferred;
    }
    return first;
}

AVSampleFormat PickSampleFmt(const AVCodec* codec, AVSampleFormat preferred) {
    const void* configs = nullptr;
    if (avcodec_get_supported_config(nullptr, codec,
                                     AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                                     &configs, nullptr) < 0 || !configs)
        return preferred;
    const AVSampleFormat* fmts = static_cast<const AVSampleFormat*>(configs);
    AVSampleFormat first = AV_SAMPLE_FMT_NONE;
    for (int i = 0; fmts[i] != AV_SAMPLE_FMT_NONE; ++i) {
        if (first == AV_SAMPLE_FMT_NONE) first = fmts[i];
        if (fmts[i] == preferred) return preferred;
    }
    return first;
}

int PickSampleRate(const AVCodec* codec, int preferred) {
    const void* configs = nullptr;
    if (avcodec_get_supported_config(nullptr, codec,
                                     AV_CODEC_CONFIG_SAMPLE_RATE, 0, &configs,
                                     nullptr) < 0 || !configs)
        return preferred;
    const int* rates = static_cast<const int*>(configs);
    int best = 0;
    for (int i = 0; rates[i] != 0; ++i) {
        if (rates[i] == preferred) return preferred;
        if (!best || abs(rates[i] - preferred) < abs(best - preferred))
            best = rates[i];
    }
    return best ? best : preferred;
}

HRESULT MakeVideoType(const GUID& subtype, int width, int height,
                      UINT32 fpsNum, UINT32 fpsDen, UINT32 bitrate,
                      IMFMediaType** ppType) {
    ComPtr<IMFMediaType> mt;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    mt->SetGUID(MF_MT_SUBTYPE, subtype);
    mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (width > 0 && height > 0) {
        MFSetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, (UINT32)width,
                           (UINT32)height);
        if (subtype == MFVideoFormat_NV12) {
            mt->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)width);
            mt->SetUINT32(MF_MT_SAMPLE_SIZE,
                          (UINT32)(width * height * 3 / 2));
            mt->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
            mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        } else if (subtype == MFVideoFormat_RGB32) {
            mt->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)(width * 4));
            mt->SetUINT32(MF_MT_SAMPLE_SIZE, (UINT32)(width * height * 4));
            mt->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
            mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        }
    }
    if (fpsNum > 0 && fpsDen > 0)
        MFSetAttributeRatio(mt.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
    MFSetAttributeRatio(mt.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (bitrate > 0) mt->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
    *ppType = mt.Detach();
    return S_OK;
}

HRESULT MakeAudioType(const GUID& subtype, int sampleRate, int channels,
                      UINT32 bitrate, IMFMediaType** ppType) {
    ComPtr<IMFMediaType> mt;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    mt->SetGUID(MF_MT_SUBTYPE, subtype);
    if (channels > 0) mt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)channels);
    if (sampleRate > 0)
        mt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)sampleRate);
    if (subtype == MFAudioFormat_PCM || subtype == MFAudioFormat_Float) {
        UINT32 bits = (subtype == MFAudioFormat_Float) ? 32 : 16;
        UINT32 blockAlign = (UINT32)channels * (bits / 8);
        mt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, bits);
        mt->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, blockAlign);
        if (sampleRate > 0)
            mt->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                          (UINT32)sampleRate * blockAlign);
        mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    } else if (bitrate > 0) {
        mt->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
        mt->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bitrate / 8);
    }
    *ppType = mt.Detach();
    return S_OK;
}

bool GetSubtype(IMFMediaType* pType, const GUID& major, GUID* pSubtype) {
    GUID actualMajor = GUID_NULL;
    if (FAILED(pType->GetGUID(MF_MT_MAJOR_TYPE, &actualMajor)) ||
        actualMajor != major)
        return false;
    return SUCCEEDED(pType->GetGUID(MF_MT_SUBTYPE, pSubtype));
}

} // namespace

// ============================================================================
// CStarMftBase
// ============================================================================
CStarMftBase::CStarMftBase() : m_cRef(1) { DllAddRef(); }
CStarMftBase::~CStarMftBase() { DllRelease(); }

HRESULT CStarMftBase::CloneMediaType(IMFMediaType* pType,
                                     IMFMediaType** ppClone) {
    ComPtr<IMFMediaType> clone;
    HRESULT hr = MFCreateMediaType(&clone);
    if (FAILED(hr)) return hr;
    hr = pType->CopyAllItems(clone.Get());
    if (FAILED(hr)) return hr;
    *ppClone = clone.Detach();
    return S_OK;
}

HRESULT CStarMftBase::FillOutputSample(MFT_OUTPUT_DATA_BUFFER* pOut,
                                       const uint8_t* pData, size_t size,
                                       LONGLONG sampleTime,
                                       LONGLONG sampleDuration,
                                       bool cleanPoint, bool morePending) {
    ComPtr<IMFSample> sample = pOut->pSample;
    if (!sample) {
        HRESULT hr = MFCreateSample(&sample);
        if (FAILED(hr)) return hr;
        ComPtr<IMFMediaBuffer> buffer;
        hr = MFCreateMemoryBuffer((DWORD)std::max<size_t>(size, 1), &buffer);
        if (FAILED(hr)) return hr;
        sample->AddBuffer(buffer.Get());
        pOut->pSample = sample.Get();
        pOut->pSample->AddRef();
    }
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = sample->ConvertToContiguousBuffer(&buffer);
    if (FAILED(hr)) return hr;
    BYTE* pDst = nullptr;
    DWORD maxLen = 0;
    hr = buffer->Lock(&pDst, &maxLen, nullptr);
    if (FAILED(hr)) return hr;
    if (maxLen < size) {
        buffer->Unlock();
        return MF_E_BUFFERTOOSMALL;
    }
    if (size > 0) memcpy(pDst, pData, size);
    buffer->Unlock();
    buffer->SetCurrentLength((DWORD)size);
    sample->SetSampleTime(sampleTime);
    if (sampleDuration > 0) sample->SetSampleDuration(sampleDuration);
    if (cleanPoint) sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    pOut->dwStatus = morePending ? MFT_OUTPUT_DATA_BUFFER_INCOMPLETE : 0;
    return S_OK;
}

IFACEMETHODIMP CStarMftBase::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFTransform)) {
        *ppv = static_cast<IMFTransform*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}
IFACEMETHODIMP_(ULONG) CStarMftBase::AddRef() {
    return InterlockedIncrement(&m_cRef);
}
IFACEMETHODIMP_(ULONG) CStarMftBase::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarMftBase::GetStreamLimits(DWORD* inMin, DWORD* inMax,
                                             DWORD* outMin, DWORD* outMax) {
    if (!inMin || !inMax || !outMin || !outMax) return E_POINTER;
    *inMin = *inMax = *outMin = *outMax = 1;
    return S_OK;
}
IFACEMETHODIMP CStarMftBase::GetStreamCount(DWORD* pcIn, DWORD* pcOut) {
    if (!pcIn || !pcOut) return E_POINTER;
    *pcIn = *pcOut = 1;
    return S_OK;
}
IFACEMETHODIMP CStarMftBase::GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*) {
    return E_NOTIMPL; // fixed stream ID 0
}
IFACEMETHODIMP CStarMftBase::GetInputStreamInfo(DWORD id,
                                                MFT_INPUT_STREAM_INFO* pInfo) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pInfo) return E_POINTER;
    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES |
                     MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
    return S_OK;
}
IFACEMETHODIMP CStarMftBase::GetOutputStreamInfo(
    DWORD id, MFT_OUTPUT_STREAM_INFO* pInfo) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pInfo) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES |
                     MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                     MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    pInfo->cbSize = OutputSampleSize();
    if (pInfo->cbSize > 0)
        pInfo->dwFlags |= MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
    return S_OK;
}
IFACEMETHODIMP CStarMftBase::GetAttributes(IMFAttributes** p) {
    if (p) *p = nullptr;
    return E_NOTIMPL;
}
IFACEMETHODIMP CStarMftBase::GetInputStreamAttributes(DWORD, IMFAttributes** p) {
    if (p) *p = nullptr;
    return E_NOTIMPL;
}
IFACEMETHODIMP CStarMftBase::GetOutputStreamAttributes(DWORD, IMFAttributes** p) {
    if (p) *p = nullptr;
    return E_NOTIMPL;
}
IFACEMETHODIMP CStarMftBase::DeleteInputStream(DWORD) { return E_NOTIMPL; }
IFACEMETHODIMP CStarMftBase::AddInputStreams(DWORD, DWORD*) { return E_NOTIMPL; }

IFACEMETHODIMP CStarMftBase::GetInputAvailableType(DWORD id, DWORD idx,
                                                   IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    *ppType = nullptr;
    std::lock_guard<std::mutex> lock(m_lock);
    return GetAvailableInputType(idx, ppType);
}
IFACEMETHODIMP CStarMftBase::GetOutputAvailableType(DWORD id, DWORD idx,
                                                    IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    *ppType = nullptr;
    std::lock_guard<std::mutex> lock(m_lock);
    return GetAvailableOutputType(idx, ppType);
}

IFACEMETHODIMP CStarMftBase::SetInputType(DWORD id, IMFMediaType* pType,
                                          DWORD dwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!pType) {
        if (!(dwFlags & MFT_SET_TYPE_TEST_ONLY)) {
            m_inputType.Reset();
            OnTypesCleared();
        }
        return S_OK;
    }
    HRESULT hr = ValidateInputType(pType);
    if (FAILED(hr)) return hr;
    if (dwFlags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
    ComPtr<IMFMediaType> clone;
    hr = CloneMediaType(pType, &clone);
    if (FAILED(hr)) return hr;
    m_inputType = clone;
    return OnInputTypeSet();
}

IFACEMETHODIMP CStarMftBase::SetOutputType(DWORD id, IMFMediaType* pType,
                                           DWORD dwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!pType) {
        if (!(dwFlags & MFT_SET_TYPE_TEST_ONLY)) {
            m_outputType.Reset();
            OnTypesCleared();
        }
        return S_OK;
    }
    HRESULT hr = ValidateOutputType(pType);
    if (FAILED(hr)) return hr;
    if (dwFlags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
    ComPtr<IMFMediaType> clone;
    hr = CloneMediaType(pType, &clone);
    if (FAILED(hr)) return hr;
    m_outputType = clone;
    return OnOutputTypeSet();
}

IFACEMETHODIMP CStarMftBase::GetInputCurrentType(DWORD id, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    *ppType = m_inputType.Get();
    (*ppType)->AddRef();
    return S_OK;
}
IFACEMETHODIMP CStarMftBase::GetOutputCurrentType(DWORD id, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    *ppType = m_outputType.Get();
    (*ppType)->AddRef();
    return S_OK;
}
IFACEMETHODIMP CStarMftBase::GetInputStatus(DWORD id, DWORD* pdwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pdwFlags) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    *pdwFlags = InputAccepting() ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
    return S_OK;
}
IFACEMETHODIMP CStarMftBase::GetOutputStatus(DWORD* pdwFlags) {
    if (!pdwFlags) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    *pdwFlags = OutputReady() ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
    return S_OK;
}
IFACEMETHODIMP CStarMftBase::SetOutputBounds(LONGLONG, LONGLONG) {
    return E_NOTIMPL;
}
IFACEMETHODIMP CStarMftBase::ProcessEvent(DWORD, IMFMediaEvent*) {
    return E_NOTIMPL;
}
IFACEMETHODIMP CStarMftBase::ProcessMessage(MFT_MESSAGE_TYPE eMessage,
                                            ULONG_PTR) {
    std::lock_guard<std::mutex> lock(m_lock);
    switch (eMessage) {
    case MFT_MESSAGE_COMMAND_FLUSH: return OnFlush();
    case MFT_MESSAGE_COMMAND_DRAIN: return OnDrain();
    default: return S_OK; // BEGIN/END_STREAMING, MARKER, etc.: no-op
    }
}

// ============================================================================
// CStarMftVideoEncoder
// ============================================================================
CStarMftVideoEncoder::CStarMftVideoEncoder()
    : m_codecId(AV_CODEC_ID_NONE), m_codecCtx(nullptr), m_swsCtx(nullptr),
      m_frame(nullptr), m_inWidth(0), m_inHeight(0), m_outWidth(0),
      m_outHeight(0), m_fpsNum(30), m_fpsDen(1), m_bitrate(0),
      m_inputRGB32(false), m_frameIndex(0) {}

CStarMftVideoEncoder::~CStarMftVideoEncoder() { CloseEncoder(); }

void CStarMftVideoEncoder::CloseEncoder() {
    m_outQueue.clear();
    if (m_frame) av_frame_free(&m_frame);
    if (m_swsCtx) { sws_freeContext(m_swsCtx); m_swsCtx = nullptr; }
    if (m_codecCtx) avcodec_free_context(&m_codecCtx);
    m_frameIndex = 0;
}

AVCodecID CStarMftVideoEncoder::MapSubtypeToCodecId(const GUID& subtype) {
    if (subtype == MFVideoFormat_H264) return AV_CODEC_ID_H264;
    if (subtype == MFVideoFormat_HEVC) return AV_CODEC_ID_HEVC;
    if (subtype == MFVideoFormat_AV1)  return AV_CODEC_ID_AV1;
    if (subtype == MFVideoFormat_VP90) return AV_CODEC_ID_VP9;
    return AV_CODEC_ID_NONE;
}

const AVCodec* CStarMftVideoEncoder::FindEncoder(AVCodecID codecId) {
    switch (codecId) {
    case AV_CODEC_ID_H264: {
        static const char* names[] = { "libx264", "libopenh264" };
        return FindEncoderFor(codecId, names, 2);
    }
    case AV_CODEC_ID_HEVC: {
        static const char* names[] = { "libx265", "libkvazaar" };
        return FindEncoderFor(codecId, names, 2);
    }
    case AV_CODEC_ID_AV1: {
        static const char* names[] = { "libsvtav1", "libaom-av1", "librav1e" };
        return FindEncoderFor(codecId, names, 3);
    }
    case AV_CODEC_ID_VP9: {
        static const char* names[] = { "libvpx-vp9" };
        return FindEncoderFor(codecId, names, 1);
    }
    default: return nullptr;
    }
}

void CStarMftVideoEncoder::BuildSupportedOutputTypes(
    std::vector<GUID>& outSubtypes) {
    const GUID candidates[] = { MFVideoFormat_H264, MFVideoFormat_HEVC,
                                MFVideoFormat_AV1, MFVideoFormat_VP90 };
    outSubtypes.clear();
    for (const GUID& g : candidates)
        if (FindEncoder(MapSubtypeToCodecId(g))) outSubtypes.push_back(g);
}

void CStarMftVideoEncoder::GetRegistrationTypes(
    std::vector<MFT_REGISTER_TYPE_INFO>& inTypes,
    std::vector<MFT_REGISTER_TYPE_INFO>& outTypes) {
    inTypes.clear();
    outTypes.clear();
    inTypes.push_back({ MFMediaType_Video, MFVideoFormat_NV12 });
    inTypes.push_back({ MFMediaType_Video, MFVideoFormat_RGB32 });
    std::vector<GUID> subs;
    BuildSupportedOutputTypes(subs);
    for (const GUID& g : subs)
        outTypes.push_back({ MFMediaType_Video, g });
}

HRESULT CStarMftVideoEncoder::ValidateInputType(IMFMediaType* pType) {
    GUID subtype = GUID_NULL;
    if (!GetSubtype(pType, MFMediaType_Video, &subtype))
        return MF_E_INVALIDMEDIATYPE;
    if (subtype != MFVideoFormat_NV12 && subtype != MFVideoFormat_RGB32)
        return MF_E_INVALIDMEDIATYPE;
    UINT32 w = 0, h = 0;
    if (FAILED(MFGetAttributeSize(pType, MF_MT_FRAME_SIZE, &w, &h)) ||
        w == 0 || h == 0)
        return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

HRESULT CStarMftVideoEncoder::ValidateOutputType(IMFMediaType* pType) {
    GUID subtype = GUID_NULL;
    if (!GetSubtype(pType, MFMediaType_Video, &subtype))
        return MF_E_INVALIDMEDIATYPE;
    AVCodecID codecId = MapSubtypeToCodecId(subtype);
    if (codecId == AV_CODEC_ID_NONE) return MF_E_INVALIDMEDIATYPE;
    // Fail cleanly here if this FFmpeg build has no such encoder (e.g. no
    // libx264): accepting the type and failing later would strand the
    // pipeline mid-stream.
    if (!FindEncoder(codecId)) return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

HRESULT CStarMftVideoEncoder::GetAvailableInputType(DWORD dwIndex,
                                                    IMFMediaType** ppType) {
    if (dwIndex > 1) return MF_E_NO_MORE_TYPES;
    return MakeVideoType(dwIndex == 0 ? MFVideoFormat_NV12
                                      : MFVideoFormat_RGB32,
                         m_outWidth, m_outHeight, m_fpsNum, m_fpsDen, 0,
                         ppType);
}

HRESULT CStarMftVideoEncoder::GetAvailableOutputType(DWORD dwIndex,
                                                     IMFMediaType** ppType) {
    std::vector<GUID> subs;
    BuildSupportedOutputTypes(subs);
    if (dwIndex >= subs.size()) return MF_E_NO_MORE_TYPES;
    int w = m_inWidth, h = m_inHeight;
    UINT32 iw = 0, ih = 0;
    if (m_inputType &&
        SUCCEEDED(MFGetAttributeSize(m_inputType.Get(), MF_MT_FRAME_SIZE,
                                     &iw, &ih))) {
        w = (int)iw; h = (int)ih;
    }
    return MakeVideoType(subs[dwIndex], w, h, m_fpsNum, m_fpsDen, m_bitrate,
                         ppType);
}

HRESULT CStarMftVideoEncoder::OpenEncoderIfReady() {
    CloseEncoder();
    if (!m_inputType || !m_outputType) return S_OK; // wait for the other type

    GUID inSub = GUID_NULL, outSub = GUID_NULL;
    GetSubtype(m_inputType.Get(), MFMediaType_Video, &inSub);
    GetSubtype(m_outputType.Get(), MFMediaType_Video, &outSub);
    m_inputRGB32 = (inSub == MFVideoFormat_RGB32);
    m_codecId = MapSubtypeToCodecId(outSub);

    UINT32 w = 0, h = 0;
    MFGetAttributeSize(m_inputType.Get(), MF_MT_FRAME_SIZE, &w, &h);
    m_inWidth = (int)w; m_inHeight = (int)h;
    m_outWidth = m_inWidth; m_outHeight = m_inHeight;
    if (SUCCEEDED(MFGetAttributeSize(m_outputType.Get(), MF_MT_FRAME_SIZE,
                                     &w, &h)) && w > 0 && h > 0) {
        m_outWidth = (int)w; m_outHeight = (int)h;
    }
    UINT32 fn = 0, fd = 0;
    if (SUCCEEDED(MFGetAttributeRatio(m_inputType.Get(), MF_MT_FRAME_RATE,
                                      &fn, &fd)) && fn > 0 && fd > 0) {
        m_fpsNum = fn; m_fpsDen = fd;
    }
    m_bitrate = 0;
    m_outputType->GetUINT32(MF_MT_AVG_BITRATE, &m_bitrate);
    if (m_bitrate == 0) {
        // ~0.1 bits/pixel/frame default, clamped to a sane range.
        int64_t est = (int64_t)m_outWidth * m_outHeight *
                      (m_fpsNum / std::max<UINT32>(m_fpsDen, 1)) / 10;
        m_bitrate = (UINT32)std::clamp<int64_t>(est, 200000, 50000000);
    }

    const AVCodec* codec = FindEncoder(m_codecId);
    if (!codec) return MF_E_INVALIDMEDIATYPE;
    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) return E_OUTOFMEMORY;
    m_codecCtx->width = m_outWidth;
    m_codecCtx->height = m_outHeight;
    m_codecCtx->time_base = AVRational{(int)m_fpsDen, (int)m_fpsNum};
    m_codecCtx->framerate = AVRational{(int)m_fpsNum, (int)m_fpsDen};
    m_codecCtx->bit_rate = m_bitrate;
    m_codecCtx->pix_fmt = PickPixFmt(codec, AV_PIX_FMT_YUV420P);
    m_codecCtx->gop_size = (int)(m_fpsNum / std::max<UINT32>(m_fpsDen, 1)) * 2;
    if (m_codecCtx->gop_size <= 0) m_codecCtx->gop_size = 60;
    m_codecCtx->max_b_frames = 0; // low latency; MFT consumers dislike reorder
    m_codecCtx->thread_count = 0;
    // Global header so extradata (SPS/PPS etc.) is available for the type.
    m_codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    if (avcodec_open2(m_codecCtx, codec, nullptr) < 0) {
        CloseEncoder();
        return MF_E_INVALIDMEDIATYPE;
    }

    m_frame = av_frame_alloc();
    if (!m_frame) { CloseEncoder(); return E_OUTOFMEMORY; }
    m_frame->format = m_codecCtx->pix_fmt;
    m_frame->width = m_outWidth;
    m_frame->height = m_outHeight;
    if (av_frame_get_buffer(m_frame, 32) < 0) {
        CloseEncoder();
        return E_OUTOFMEMORY;
    }

    // Publish codec extradata on our copy of the output type so a downstream
    // decoder/muxer can initialise without parsing the first sample.
    if (m_codecCtx->extradata && m_codecCtx->extradata_size > 0) {
        m_outputType->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER,
                              m_codecCtx->extradata,
                              (UINT32)m_codecCtx->extradata_size);
        m_outputType->SetBlob(MF_MT_USER_DATA, m_codecCtx->extradata,
                              (UINT32)m_codecCtx->extradata_size);
    }
    m_outputType->SetUINT32(MF_MT_AVG_BITRATE, m_bitrate);
    return S_OK;
}

HRESULT CStarMftVideoEncoder::ReceivePackets() {
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) return E_OUTOFMEMORY;
    HRESULT hr = S_OK;
    while (true) {
        int ret = avcodec_receive_packet(m_codecCtx, pkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
        if (ret < 0) { hr = E_FAIL; break; }
        StarEncodedSample sample;
        sample.data.assign(pkt->data, pkt->data + pkt->size);
        // Encoder time_base is 1/fps; convert PTS/DTS to 100-ns.
        int64_t ts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
        sample.sampleTime = (ts == AV_NOPTS_VALUE)
            ? 0
            : av_rescale_q(ts, m_codecCtx->time_base,
                           AVRational{1, (int)kHnsPerSecond});
        sample.sampleDuration = (pkt->duration > 0)
            ? av_rescale_q(pkt->duration, m_codecCtx->time_base,
                           AVRational{1, (int)kHnsPerSecond})
            : (LONGLONG)(kHnsPerSecond * m_fpsDen / m_fpsNum);
        sample.cleanPoint = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
        m_outQueue.push_back(std::move(sample));
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    return hr;
}

HRESULT CStarMftVideoEncoder::OnFlush() {
    m_outQueue.clear();
    if (m_codecCtx) avcodec_flush_buffers(m_codecCtx);
    return S_OK;
}

HRESULT CStarMftVideoEncoder::OnDrain() {
    if (!m_codecCtx) return S_OK;
    avcodec_send_frame(m_codecCtx, nullptr); // flush delayed frames
    return ReceivePackets();
}

IFACEMETHODIMP CStarMftVideoEncoder::ProcessInput(DWORD id, IMFSample* pSample,
                                                  DWORD) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pSample) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_codecCtx || !m_frame) return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (m_outQueue.size() >= 8) return MF_E_NOTACCEPTING;

    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = pSample->ConvertToContiguousBuffer(&buffer);
    if (FAILED(hr)) return hr;
    BYTE* pData = nullptr;
    DWORD curLen = 0;
    hr = buffer->Lock(&pData, nullptr, &curLen);
    if (FAILED(hr)) return hr;

    AVPixelFormat srcFmt = m_inputRGB32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
    m_swsCtx = sws_getCachedContext(m_swsCtx, m_inWidth, m_inHeight, srcFmt,
                                    m_outWidth, m_outHeight,
                                    (AVPixelFormat)m_frame->format,
                                    SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!m_swsCtx) { buffer->Unlock(); return E_OUTOFMEMORY; }
    if (av_frame_make_writable(m_frame) < 0) {
        buffer->Unlock();
        return E_OUTOFMEMORY;
    }
    const uint8_t* srcPlanes[4] = {};
    int srcStrides[4] = {};
    if (m_inputRGB32) {
        srcPlanes[0] = pData;
        srcStrides[0] = m_inWidth * 4;
    } else {
        srcPlanes[0] = pData;
        srcPlanes[1] = pData + (size_t)m_inWidth * (size_t)m_inHeight;
        srcStrides[0] = m_inWidth;
        srcStrides[1] = m_inWidth;
    }
    sws_scale(m_swsCtx, srcPlanes, srcStrides, 0, m_inHeight,
              m_frame->data, m_frame->linesize);
    buffer->Unlock();

    LONGLONG sampleTime = 0;
    if (SUCCEEDED(pSample->GetSampleTime(&sampleTime))) {
        m_frame->pts = av_rescale_q(sampleTime,
                                    AVRational{1, (int)kHnsPerSecond},
                                    m_codecCtx->time_base);
    } else {
        m_frame->pts = m_frameIndex;
    }
    ++m_frameIndex;

    int ret = avcodec_send_frame(m_codecCtx, m_frame);
    if (ret == AVERROR(EAGAIN)) {
        // Drain first, then retry once.
        ReceivePackets();
        ret = avcodec_send_frame(m_codecCtx, m_frame);
    }
    if (ret < 0) return E_FAIL;
    return ReceivePackets();
}

IFACEMETHODIMP CStarMftVideoEncoder::ProcessOutput(
    DWORD, DWORD cOutputBufferCount, MFT_OUTPUT_DATA_BUFFER* pOutputSamples,
    DWORD* pdwStatus) {
    if (!pOutputSamples || !pdwStatus || cOutputBufferCount < 1)
        return E_INVALIDARG;
    *pdwStatus = 0;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_outQueue.empty()) return MF_E_TRANSFORM_NEED_MORE_INPUT;
    StarEncodedSample sample = std::move(m_outQueue.front());
    m_outQueue.pop_front();
    return FillOutputSample(&pOutputSamples[0], sample.data.data(),
                            sample.data.size(), sample.sampleTime,
                            sample.sampleDuration, sample.cleanPoint,
                            !m_outQueue.empty());
}

// ============================================================================
// CStarMftAudioEncoder
// ============================================================================
CStarMftAudioEncoder::CStarMftAudioEncoder()
    : m_codecId(AV_CODEC_ID_NONE), m_codecCtx(nullptr), m_swrCtx(nullptr),
      m_inSampleRate(48000), m_inChannels(2), m_inputFloat(false),
      m_outSampleRate(48000), m_outChannels(2), m_bitrate(0),
      m_stagingPlanar(false), m_stagedSamples(0), m_nextPts100ns(0),
      m_havePts(false) {}

CStarMftAudioEncoder::~CStarMftAudioEncoder() { CloseEncoder(); }

void CStarMftAudioEncoder::CloseEncoder() {
    m_outQueue.clear();
    m_staging.clear();
    m_stagedSamples = 0;
    m_havePts = false;
    if (m_swrCtx) swr_free(&m_swrCtx);
    if (m_codecCtx) avcodec_free_context(&m_codecCtx);
}

AVCodecID CStarMftAudioEncoder::MapSubtypeToCodecId(const GUID& subtype) {
    if (subtype == MFAudioFormat_AAC)  return AV_CODEC_ID_AAC;
    if (subtype == MFAudioFormat_Opus) return AV_CODEC_ID_OPUS;
    if (subtype == MFAudioFormat_FLAC) return AV_CODEC_ID_FLAC;
    return AV_CODEC_ID_NONE;
}

const AVCodec* CStarMftAudioEncoder::FindEncoder(AVCodecID codecId) {
    switch (codecId) {
    case AV_CODEC_ID_AAC: {
        static const char* names[] = { "libfdk_aac", "aac" };
        return FindEncoderFor(codecId, names, 2);
    }
    case AV_CODEC_ID_OPUS: {
        static const char* names[] = { "libopus", "opus" };
        return FindEncoderFor(codecId, names, 2);
    }
    case AV_CODEC_ID_FLAC: {
        static const char* names[] = { "flac" };
        return FindEncoderFor(codecId, names, 1);
    }
    default: return nullptr;
    }
}

void CStarMftAudioEncoder::BuildSupportedOutputTypes(
    std::vector<GUID>& outSubtypes) {
    const GUID candidates[] = { MFAudioFormat_AAC, MFAudioFormat_Opus,
                                MFAudioFormat_FLAC };
    outSubtypes.clear();
    for (const GUID& g : candidates)
        if (FindEncoder(MapSubtypeToCodecId(g))) outSubtypes.push_back(g);
}

void CStarMftAudioEncoder::GetRegistrationTypes(
    std::vector<MFT_REGISTER_TYPE_INFO>& inTypes,
    std::vector<MFT_REGISTER_TYPE_INFO>& outTypes) {
    inTypes.clear();
    outTypes.clear();
    inTypes.push_back({ MFMediaType_Audio, MFAudioFormat_PCM });
    inTypes.push_back({ MFMediaType_Audio, MFAudioFormat_Float });
    std::vector<GUID> subs;
    BuildSupportedOutputTypes(subs);
    for (const GUID& g : subs)
        outTypes.push_back({ MFMediaType_Audio, g });
}

HRESULT CStarMftAudioEncoder::ValidateInputType(IMFMediaType* pType) {
    GUID subtype = GUID_NULL;
    if (!GetSubtype(pType, MFMediaType_Audio, &subtype))
        return MF_E_INVALIDMEDIATYPE;
    if (subtype != MFAudioFormat_PCM && subtype != MFAudioFormat_Float)
        return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

HRESULT CStarMftAudioEncoder::ValidateOutputType(IMFMediaType* pType) {
    GUID subtype = GUID_NULL;
    if (!GetSubtype(pType, MFMediaType_Audio, &subtype))
        return MF_E_INVALIDMEDIATYPE;
    AVCodecID codecId = MapSubtypeToCodecId(subtype);
    if (codecId == AV_CODEC_ID_NONE) return MF_E_INVALIDMEDIATYPE;
    if (!FindEncoder(codecId)) return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

HRESULT CStarMftAudioEncoder::GetAvailableInputType(DWORD dwIndex,
                                                    IMFMediaType** ppType) {
    if (dwIndex > 1) return MF_E_NO_MORE_TYPES;
    return MakeAudioType(dwIndex == 0 ? MFAudioFormat_PCM
                                      : MFAudioFormat_Float,
                         m_outSampleRate, m_outChannels, 0, ppType);
}

HRESULT CStarMftAudioEncoder::GetAvailableOutputType(DWORD dwIndex,
                                                     IMFMediaType** ppType) {
    std::vector<GUID> subs;
    BuildSupportedOutputTypes(subs);
    if (dwIndex >= subs.size()) return MF_E_NO_MORE_TYPES;
    int rate = m_inSampleRate, channels = m_inChannels;
    UINT32 v = 0;
    if (m_inputType) {
        if (SUCCEEDED(m_inputType->GetUINT32(
                MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v > 0)
            rate = (int)v;
        if (SUCCEEDED(m_inputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) &&
            v > 0)
            channels = (int)v;
    }
    return MakeAudioType(subs[dwIndex], rate, channels, m_bitrate, ppType);
}

HRESULT CStarMftAudioEncoder::OpenEncoderIfReady() {
    CloseEncoder();
    if (!m_inputType || !m_outputType) return S_OK;

    GUID inSub = GUID_NULL, outSub = GUID_NULL;
    GetSubtype(m_inputType.Get(), MFMediaType_Audio, &inSub);
    GetSubtype(m_outputType.Get(), MFMediaType_Audio, &outSub);
    m_inputFloat = (inSub == MFAudioFormat_Float);
    m_codecId = MapSubtypeToCodecId(outSub);

    UINT32 v = 0;
    m_inSampleRate = 48000; m_inChannels = 2;
    if (SUCCEEDED(m_inputType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) &&
        v > 0)
        m_inSampleRate = (int)v;
    if (SUCCEEDED(m_inputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
        m_inChannels = std::min<int>((int)v, 8);
    m_outSampleRate = m_inSampleRate;
    m_outChannels = m_inChannels;
    if (SUCCEEDED(m_outputType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) &&
        v > 0)
        m_outSampleRate = (int)v;
    if (SUCCEEDED(m_outputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
        m_outChannels = std::min<int>((int)v, 8);
    m_bitrate = 0;
    m_outputType->GetUINT32(MF_MT_AVG_BITRATE, &m_bitrate);
    if (m_bitrate == 0 && m_codecId != AV_CODEC_ID_FLAC)
        m_bitrate = (m_codecId == AV_CODEC_ID_OPUS) ? 96000 : 128000;

    const AVCodec* codec = FindEncoder(m_codecId);
    if (!codec) return MF_E_INVALIDMEDIATYPE;

    // Opus only accepts 8/12/16/24/48 kHz; AAC/FLAC have their own lists.
    m_outSampleRate = PickSampleRate(codec, m_outSampleRate);

    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) return E_OUTOFMEMORY;
    m_codecCtx->sample_rate = m_outSampleRate;
    av_channel_layout_default(&m_codecCtx->ch_layout, m_outChannels);
    AVSampleFormat preferred = AV_SAMPLE_FMT_FLTP;
    if (m_codecId == AV_CODEC_ID_OPUS) preferred = AV_SAMPLE_FMT_FLT;
    if (m_codecId == AV_CODEC_ID_FLAC) preferred = AV_SAMPLE_FMT_S16;
    m_codecCtx->sample_fmt = PickSampleFmt(codec, preferred);
    m_codecCtx->bit_rate = m_bitrate;
    m_codecCtx->time_base = AVRational{1, m_outSampleRate};
    m_codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    m_stagingPlanar = av_sample_fmt_is_planar(m_codecCtx->sample_fmt) != 0;

    if (avcodec_open2(m_codecCtx, codec, nullptr) < 0) {
        CloseEncoder();
        return MF_E_INVALIDMEDIATYPE;
    }

    // Reflect the actual rate/channels/bitrate + extradata on the output type.
    m_outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,
                            (UINT32)m_outSampleRate);
    m_outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)m_outChannels);
    if (m_bitrate > 0) {
        m_outputType->SetUINT32(MF_MT_AVG_BITRATE, m_bitrate);
        m_outputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                                m_bitrate / 8);
    }
    if (m_codecCtx->extradata && m_codecCtx->extradata_size > 0)
        m_outputType->SetBlob(MF_MT_USER_DATA, m_codecCtx->extradata,
                              (UINT32)m_codecCtx->extradata_size);
    return S_OK;
}

HRESULT CStarMftAudioEncoder::ReceivePackets() {
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) return E_OUTOFMEMORY;
    HRESULT hr = S_OK;
    while (true) {
        int ret = avcodec_receive_packet(m_codecCtx, pkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
        if (ret < 0) { hr = E_FAIL; break; }
        StarEncodedSample sample;
        sample.data.assign(pkt->data, pkt->data + pkt->size);
        int64_t ts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
        sample.sampleTime = (ts == AV_NOPTS_VALUE)
            ? 0
            : av_rescale_q(ts, m_codecCtx->time_base,
                           AVRational{1, (int)kHnsPerSecond});
        sample.sampleDuration = (pkt->duration > 0)
            ? av_rescale_q(pkt->duration, m_codecCtx->time_base,
                           AVRational{1, (int)kHnsPerSecond})
            : 0;
        sample.cleanPoint = true; // every audio packet is a sync point
        m_outQueue.push_back(std::move(sample));
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    return hr;
}

HRESULT CStarMftAudioEncoder::EncodeStaged(bool flushTail) {
    if (!m_codecCtx) return MF_E_TRANSFORM_TYPE_NOT_SET;
    const int bytesPerSample = av_get_bytes_per_sample(m_codecCtx->sample_fmt);
    const int planes = m_stagingPlanar ? m_outChannels : 1;
    const int frameSize = m_codecCtx->frame_size;
    const bool variable = (m_codecCtx->codec->capabilities &
                           AV_CODEC_CAP_VARIABLE_FRAME_SIZE) != 0;

    while (m_stagedSamples > 0 &&
           (variable || frameSize <= 0 || m_stagedSamples >= frameSize ||
            flushTail)) {
        int take = m_stagedSamples;
        if (!variable && frameSize > 0) take = std::min(take, frameSize);
        int frameSamples = take;
        if (!variable && frameSize > 0 && flushTail && take < frameSize)
            frameSamples = frameSize; // zero-pad the final partial frame

        AVFrame* frame = av_frame_alloc();
        if (!frame) return E_OUTOFMEMORY;
        frame->format = m_codecCtx->sample_fmt;
        frame->sample_rate = m_outSampleRate;
        frame->nb_samples = frameSamples;
        av_channel_layout_copy(&frame->ch_layout, &m_codecCtx->ch_layout);
        if (av_frame_get_buffer(frame, 0) < 0) {
            av_frame_free(&frame);
            return E_OUTOFMEMORY;
        }
        const size_t planeStride =
            m_staging.empty() ? 0 : m_staging.size() / (size_t)planes;
        for (int p = 0; p < planes; ++p) {
            const int channelsInPlane = m_stagingPlanar ? 1 : m_outChannels;
            size_t copyBytes = (size_t)take * channelsInPlane * bytesPerSample;
            if (copyBytes > 0)
                memcpy(frame->data[p],
                       m_staging.data() + (size_t)p * planeStride, copyBytes);
            if (frameSamples > take)
                memset(frame->data[p] + copyBytes, 0,
                       (size_t)(frameSamples - take) * channelsInPlane *
                           bytesPerSample);
        }
        frame->pts = av_rescale_q(m_nextPts100ns,
                                  AVRational{1, (int)kHnsPerSecond},
                                  m_codecCtx->time_base);
        int ret = avcodec_send_frame(m_codecCtx, frame);
        av_frame_free(&frame);
        if (ret == AVERROR(EAGAIN)) {
            ReceivePackets();
            continue; // retry same staged data
        }
        if (ret < 0) return E_FAIL;

        // Drop the consumed samples from staging.
        for (int p = 0; p < planes; ++p) {
            const int channelsInPlane = m_stagingPlanar ? 1 : m_outChannels;
            size_t consumed = (size_t)take * channelsInPlane * bytesPerSample;
            uint8_t* plane = m_staging.data() + (size_t)p * planeStride;
            size_t remaining = (size_t)(m_stagedSamples - take) *
                               channelsInPlane * bytesPerSample;
            if (remaining > 0) memmove(plane, plane + consumed, remaining);
        }
        m_stagedSamples -= take;
        m_nextPts100ns += (int64_t)take * kHnsPerSecond / m_outSampleRate;
        HRESULT hr = ReceivePackets();
        if (FAILED(hr)) return hr;
        if (flushTail && m_stagedSamples == 0) break;
    }
    return S_OK;
}

HRESULT CStarMftAudioEncoder::OnFlush() {
    m_outQueue.clear();
    m_stagedSamples = 0;
    m_havePts = false;
    if (m_codecCtx) avcodec_flush_buffers(m_codecCtx);
    if (m_swrCtx) { swr_free(&m_swrCtx); m_swrCtx = nullptr; }
    return S_OK;
}

HRESULT CStarMftAudioEncoder::OnDrain() {
    if (!m_codecCtx) return S_OK;
    HRESULT hr = EncodeStaged(true);
    if (FAILED(hr)) return hr;
    avcodec_send_frame(m_codecCtx, nullptr);
    return ReceivePackets();
}

IFACEMETHODIMP CStarMftAudioEncoder::ProcessInput(DWORD id, IMFSample* pSample,
                                                  DWORD) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pSample) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_codecCtx) return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (m_outQueue.size() >= 16) return MF_E_NOTACCEPTING;

    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = pSample->ConvertToContiguousBuffer(&buffer);
    if (FAILED(hr)) return hr;
    BYTE* pData = nullptr;
    DWORD curLen = 0;
    hr = buffer->Lock(&pData, nullptr, &curLen);
    if (FAILED(hr)) return hr;

    const int inBytes = m_inputFloat ? 4 : 2;
    const int inSamples = (int)(curLen / (DWORD)(m_inChannels * inBytes));
    if (inSamples <= 0) { buffer->Unlock(); return S_OK; }

    if (!m_havePts) {
        LONGLONG sampleTime = 0;
        if (SUCCEEDED(pSample->GetSampleTime(&sampleTime)))
            m_nextPts100ns = sampleTime;
        m_havePts = true;
    }

    if (!m_swrCtx) {
        AVChannelLayout inLayout;
        av_channel_layout_default(&inLayout, m_inChannels);
        AVSampleFormat inFmt = m_inputFloat ? AV_SAMPLE_FMT_FLT
                                            : AV_SAMPLE_FMT_S16;
        int ret = swr_alloc_set_opts2(&m_swrCtx, &m_codecCtx->ch_layout,
                                      m_codecCtx->sample_fmt, m_outSampleRate,
                                      &inLayout, inFmt, m_inSampleRate, 0,
                                      nullptr);
        av_channel_layout_uninit(&inLayout);
        if (ret < 0 || swr_init(m_swrCtx) < 0) {
            buffer->Unlock();
            return E_FAIL;
        }
    }

    const int outCapacity = (int)av_rescale_rnd(
        swr_get_delay(m_swrCtx, m_inSampleRate) + inSamples, m_outSampleRate,
        m_inSampleRate, AV_ROUND_UP) + 64;
    const int bytesPerSample = av_get_bytes_per_sample(m_codecCtx->sample_fmt);
    const int planes = m_stagingPlanar ? m_outChannels : 1;

    // Grow staging (plane-major) to fit staged + newly converted samples.
    auto capacitySamples = [&]() -> int {
        if (m_staging.empty()) return 0;
        int channelsInPlane = m_stagingPlanar ? 1 : m_outChannels;
        return (int)(m_staging.size() / (size_t)planes /
                     (size_t)(channelsInPlane * bytesPerSample));
    };
    if (capacitySamples() < m_stagedSamples + outCapacity) {
        int newCapacity = std::max(m_stagedSamples + outCapacity,
                                   capacitySamples() * 2);
        int channelsInPlane = m_stagingPlanar ? 1 : m_outChannels;
        std::vector<uint8_t> grown((size_t)newCapacity * planes *
                                   channelsInPlane * bytesPerSample);
        size_t oldStride = m_staging.empty()
                               ? 0 : m_staging.size() / (size_t)planes;
        size_t newStride = grown.size() / (size_t)planes;
        for (int p = 0; p < planes; ++p) {
            size_t used = (size_t)m_stagedSamples * channelsInPlane *
                          bytesPerSample;
            if (used > 0)
                memcpy(grown.data() + (size_t)p * newStride,
                       m_staging.data() + (size_t)p * oldStride, used);
        }
        m_staging.swap(grown);
    }

    uint8_t* outPlanes[8] = {};
    size_t planeStride = m_staging.size() / (size_t)planes;
    int channelsInPlane = m_stagingPlanar ? 1 : m_outChannels;
    for (int p = 0; p < planes; ++p)
        outPlanes[p] = m_staging.data() + (size_t)p * planeStride +
                       (size_t)m_stagedSamples * channelsInPlane *
                           bytesPerSample;
    const uint8_t* inPlanes[1] = { pData };
    int converted = swr_convert(m_swrCtx, outPlanes, outCapacity, inPlanes,
                                inSamples);
    buffer->Unlock();
    if (converted < 0) return E_FAIL;
    m_stagedSamples += converted;
    return EncodeStaged(false);
}

IFACEMETHODIMP CStarMftAudioEncoder::ProcessOutput(
    DWORD, DWORD cOutputBufferCount, MFT_OUTPUT_DATA_BUFFER* pOutputSamples,
    DWORD* pdwStatus) {
    if (!pOutputSamples || !pdwStatus || cOutputBufferCount < 1)
        return E_INVALIDARG;
    *pdwStatus = 0;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_outQueue.empty()) return MF_E_TRANSFORM_NEED_MORE_INPUT;
    StarEncodedSample sample = std::move(m_outQueue.front());
    m_outQueue.pop_front();
    return FillOutputSample(&pOutputSamples[0], sample.data.data(),
                            sample.data.size(), sample.sampleTime,
                            sample.sampleDuration, sample.cleanPoint,
                            !m_outQueue.empty());
}

// ============================================================================
// CStarMftVideoProcessor
// ============================================================================
CStarMftVideoProcessor::CStarMftVideoProcessor()
    : m_swsCtx(nullptr), m_inWidth(0), m_inHeight(0), m_outWidth(0),
      m_outHeight(0), m_inputRGB32(false), m_outputRGB32(false),
      m_rotation(0) {}

CStarMftVideoProcessor::~CStarMftVideoProcessor() {
    if (m_swsCtx) sws_freeContext(m_swsCtx);
}

void CStarMftVideoProcessor::GetRegistrationTypes(
    std::vector<MFT_REGISTER_TYPE_INFO>& inTypes,
    std::vector<MFT_REGISTER_TYPE_INFO>& outTypes) {
    inTypes.clear();
    outTypes.clear();
    inTypes.push_back({ MFMediaType_Video, MFVideoFormat_NV12 });
    inTypes.push_back({ MFMediaType_Video, MFVideoFormat_RGB32 });
    outTypes.push_back({ MFMediaType_Video, MFVideoFormat_NV12 });
    outTypes.push_back({ MFMediaType_Video, MFVideoFormat_RGB32 });
}

HRESULT CStarMftVideoProcessor::ValidateInputType(IMFMediaType* pType) {
    GUID subtype = GUID_NULL;
    if (!GetSubtype(pType, MFMediaType_Video, &subtype))
        return MF_E_INVALIDMEDIATYPE;
    if (subtype != MFVideoFormat_NV12 && subtype != MFVideoFormat_RGB32)
        return MF_E_INVALIDMEDIATYPE;
    UINT32 w = 0, h = 0;
    if (FAILED(MFGetAttributeSize(pType, MF_MT_FRAME_SIZE, &w, &h)) ||
        w == 0 || h == 0)
        return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

HRESULT CStarMftVideoProcessor::ValidateOutputType(IMFMediaType* pType) {
    return ValidateInputType(pType); // same formats/sizes rules
}

HRESULT CStarMftVideoProcessor::ReadTypes() {
    if (m_inputType) {
        GUID sub = GUID_NULL;
        GetSubtype(m_inputType.Get(), MFMediaType_Video, &sub);
        m_inputRGB32 = (sub == MFVideoFormat_RGB32);
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(m_inputType.Get(), MF_MT_FRAME_SIZE,
                                         &w, &h))) {
            m_inWidth = (int)w; m_inHeight = (int)h;
        }
    }
    if (m_outputType) {
        GUID sub = GUID_NULL;
        GetSubtype(m_outputType.Get(), MFMediaType_Video, &sub);
        m_outputRGB32 = (sub == MFVideoFormat_RGB32);
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(m_outputType.Get(), MF_MT_FRAME_SIZE,
                                         &w, &h))) {
            m_outWidth = (int)w; m_outHeight = (int)h;
        }
        UINT32 rotation = 0;
        if (SUCCEEDED(m_outputType->GetUINT32(MF_MT_VIDEO_ROTATION,
                                              &rotation)) &&
            (rotation == 90 || rotation == 180 || rotation == 270)) {
            m_rotation = (int)rotation;
        } else if (m_inWidth > 0 && m_outWidth == m_inHeight &&
                   m_outHeight == m_inWidth && m_inWidth != m_inHeight) {
            m_rotation = 90; // transposed size implies a quarter turn
        } else {
            m_rotation = 0;
        }
    }
    return S_OK;
}

HRESULT CStarMftVideoProcessor::GetAvailableInputType(DWORD dwIndex,
                                                      IMFMediaType** ppType) {
    if (dwIndex > 1) return MF_E_NO_MORE_TYPES;
    return MakeVideoType(dwIndex == 0 ? MFVideoFormat_NV12
                                      : MFVideoFormat_RGB32,
                         m_outWidth, m_outHeight, 30, 1, 0, ppType);
}

HRESULT CStarMftVideoProcessor::GetAvailableOutputType(DWORD dwIndex,
                                                       IMFMediaType** ppType) {
    if (dwIndex > 1) return MF_E_NO_MORE_TYPES;
    // Default proposal: same size as input (scale/convert on request by
    // setting an output type with a different frame size).
    return MakeVideoType(dwIndex == 0 ? MFVideoFormat_NV12
                                      : MFVideoFormat_RGB32,
                         m_inWidth, m_inHeight, 30, 1, 0, ppType);
}

DWORD CStarMftVideoProcessor::OutputSampleSize() {
    if (m_outWidth <= 0 || m_outHeight <= 0) return 0;
    return m_outputRGB32 ? (DWORD)(m_outWidth * m_outHeight * 4)
                         : (DWORD)(m_outWidth * m_outHeight * 3 / 2);
}

namespace {

// Rotate one plane of `elemSize`-byte elements by 90/180/270 degrees CW.
void RotatePlane(const uint8_t* src, int srcW, int srcH, int elemSize,
                 int rotation, uint8_t* dst) {
    const int dstW = (rotation == 180) ? srcW : srcH;
    for (int y = 0; y < srcH; ++y) {
        for (int x = 0; x < srcW; ++x) {
            int dx, dy;
            switch (rotation) {
            case 90:  dx = srcH - 1 - y; dy = x; break;
            case 270: dx = y; dy = srcW - 1 - x; break;
            default:  dx = srcW - 1 - x; dy = srcH - 1 - y; break; // 180
            }
            memcpy(dst + ((size_t)dy * dstW + dx) * elemSize,
                   src + ((size_t)y * srcW + x) * elemSize, elemSize);
        }
    }
}

} // namespace

IFACEMETHODIMP CStarMftVideoProcessor::ProcessInput(DWORD id,
                                                    IMFSample* pSample,
                                                    DWORD) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pSample) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_inputType || !m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (m_outQueue.size() >= 4) return MF_E_NOTACCEPTING;
    if (m_inWidth <= 0 || m_outWidth <= 0) return MF_E_TRANSFORM_TYPE_NOT_SET;

    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = pSample->ConvertToContiguousBuffer(&buffer);
    if (FAILED(hr)) return hr;
    BYTE* pData = nullptr;
    DWORD curLen = 0;
    hr = buffer->Lock(&pData, nullptr, &curLen);
    if (FAILED(hr)) return hr;

    // Scale/convert first (to the pre-rotation size), then rotate.
    const bool quarterTurn = (m_rotation == 90 || m_rotation == 270);
    const int preW = quarterTurn ? m_outHeight : m_outWidth;
    const int preH = quarterTurn ? m_outWidth : m_outHeight;
    const size_t preSize = m_outputRGB32
                               ? (size_t)preW * preH * 4
                               : (size_t)preW * preH * 3 / 2;
    std::vector<uint8_t> pre(preSize);

    AVPixelFormat srcFmt = m_inputRGB32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
    AVPixelFormat dstFmt = m_outputRGB32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
    m_swsCtx = sws_getCachedContext(m_swsCtx, m_inWidth, m_inHeight, srcFmt,
                                    preW, preH, dstFmt, SWS_BILINEAR,
                                    nullptr, nullptr, nullptr);
    if (!m_swsCtx) { buffer->Unlock(); return E_OUTOFMEMORY; }

    const uint8_t* srcPlanes[4] = {};
    int srcStrides[4] = {};
    if (m_inputRGB32) {
        srcPlanes[0] = pData;
        srcStrides[0] = m_inWidth * 4;
    } else {
        srcPlanes[0] = pData;
        srcPlanes[1] = pData + (size_t)m_inWidth * (size_t)m_inHeight;
        srcStrides[0] = m_inWidth;
        srcStrides[1] = m_inWidth;
    }
    uint8_t* dstPlanes[4] = {};
    int dstStrides[4] = {};
    if (m_outputRGB32) {
        dstPlanes[0] = pre.data();
        dstStrides[0] = preW * 4;
    } else {
        dstPlanes[0] = pre.data();
        dstPlanes[1] = pre.data() + (size_t)preW * (size_t)preH;
        dstStrides[0] = preW;
        dstStrides[1] = preW;
    }
    sws_scale(m_swsCtx, srcPlanes, srcStrides, 0, m_inHeight, dstPlanes,
              dstStrides);
    buffer->Unlock();

    StarEncodedSample out;
    LONGLONG sampleTime = 0, sampleDuration = 0;
    pSample->GetSampleTime(&sampleTime);
    pSample->GetSampleDuration(&sampleDuration);
    out.sampleTime = sampleTime;
    out.sampleDuration = sampleDuration;
    out.cleanPoint = true;

    if (m_rotation == 0) {
        out.data = std::move(pre);
    } else if (m_outputRGB32) {
        out.data.resize((size_t)m_outWidth * m_outHeight * 4);
        RotatePlane(pre.data(), preW, preH, 4, m_rotation, out.data.data());
    } else {
        out.data.resize((size_t)m_outWidth * m_outHeight * 3 / 2);
        RotatePlane(pre.data(), preW, preH, 1, m_rotation, out.data.data());
        const int uvPreW = preW / 2, uvPreH = preH / 2;
        RotatePlane(pre.data() + (size_t)preW * preH, uvPreW, uvPreH, 2,
                    m_rotation,
                    out.data.data() + (size_t)m_outWidth * m_outHeight);
    }
    m_outQueue.push_back(std::move(out));
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoProcessor::ProcessOutput(
    DWORD, DWORD cOutputBufferCount, MFT_OUTPUT_DATA_BUFFER* pOutputSamples,
    DWORD* pdwStatus) {
    if (!pOutputSamples || !pdwStatus || cOutputBufferCount < 1)
        return E_INVALIDARG;
    *pdwStatus = 0;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_outQueue.empty()) return MF_E_TRANSFORM_NEED_MORE_INPUT;
    StarEncodedSample sample = std::move(m_outQueue.front());
    m_outQueue.pop_front();
    return FillOutputSample(&pOutputSamples[0], sample.data.data(),
                            sample.data.size(), sample.sampleTime,
                            sample.sampleDuration, sample.cleanPoint,
                            !m_outQueue.empty());
}
