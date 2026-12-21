// StarPlayer app-local MF shim -- EVR + SAR renderers. See mf_evr.h.
// Linked into mf.dll only (d3d11/dxgi/user32/gdi32/ole32). GUID constants
// for evr.h interfaces are defined here by value: INITGUID-ing evr.h would
// duplicate the mfidl GUIDs already defined in mfshim_common.cpp, and the
// shim links no mfuuid.
#include "mf_evr.h"

#include <algorithm>
#include <cstring>
#include <thread>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>

namespace shim {

// MR_VIDEO_RENDER_SERVICE {1092A86C-AB1A-459A-A336-831FBC4D11FF}
const GUID kMrVideoRenderService =
    {0x1092a86c, 0xab1a, 0x459a, {0xa3, 0x36, 0x83, 0x1f, 0xbc, 0x4d, 0x11, 0xff}};

namespace {
// IID_IMFVideoRenderer {DFDFD197-A9CA-43D8-B341-6AF3503792CD}
// IID_IMFVideoDisplayControl {A490B1E4-AB84-4D31-A1B2-181E03B1077A}
const IID kIidVideoRenderer =
    {0xdfdfd197, 0xa9ca, 0x43d8, {0xb3, 0x41, 0x6a, 0xf3, 0x50, 0x37, 0x92, 0xcd}};
const IID kIidVideoDisplayControl =
    {0xa490b1e4, 0xab84, 0x4d31, {0xa1, 0xb2, 0x18, 0x1e, 0x03, 0xb1, 0x07, 0x7a}};
// CLSID_MMDeviceEnumerator / IID_IMMDeviceEnumerator / IID_IAudioClient /
// IID_IAudioRenderClient (mmdeviceapi.h / audioclient.h values).
const CLSID kClsidMmDeviceEnumerator =
    {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
const IID kIidMmDeviceEnumerator =
    {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
const IID kIidAudioClient =
    {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
const IID kIidAudioRenderClient =
    {0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};

bool EnvFlag(const char* name) {
    char buffer[8] = {};
    DWORD n = GetEnvironmentVariableA(name, buffer, sizeof(buffer));
    return n > 0 && buffer[0] != '0';
}

// Media type handler for renderer stream sinks: accepts the raw subtypes
// the renderer can present, at any size/rate (unlike CMediaTypeHandler,
// which requires an exact format-data match with an offered type).
class CRendererTypeHandler : public IMFMediaTypeHandler, public RefCounted {
    bool m_video;
    std::vector<ComPtr<IMFMediaType>> m_types;
    ComPtr<IMFMediaType> m_current;
    std::mutex m_lock;
    bool Acceptable(IMFMediaType* type) {
        if (!type) return false;
        GUID major = GUID_NULL, subtype = GUID_NULL;
        if (FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major)) ||
            FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)))
            return false;
        if (m_video) {
            if (!IsEqualGUID(major, MFMediaType_Video)) return false;
            return IsEqualGUID(subtype, MFVideoFormat_NV12) ||
                   IsEqualGUID(subtype, MFVideoFormat_RGB32) ||
                   IsEqualGUID(subtype, MFVideoFormat_ARGB32) ||
                   IsEqualGUID(subtype, MFVideoFormat_YV12) ||
                   IsEqualGUID(subtype, MFVideoFormat_I420) ||
                   IsEqualGUID(subtype, MFVideoFormat_IYUV) ||
                   IsEqualGUID(subtype, MFVideoFormat_YUY2) ||
                   IsEqualGUID(subtype, MFVideoFormat_UYVY);
        }
        if (!IsEqualGUID(major, MFMediaType_Audio)) return false;
        return IsEqualGUID(subtype, MFAudioFormat_PCM) ||
               IsEqualGUID(subtype, MFAudioFormat_Float);
    }
public:
    explicit CRendererTypeHandler(bool video) : m_video(video) {
        auto addType = [&](REFGUID subtype) {
            ComPtr<IMFMediaType> type;
            if (FAILED(CreateMediaType(type.ReleaseAndGetAddressOf()))) return;
            type->SetGUID(MF_MT_MAJOR_TYPE,
                          video ? MFMediaType_Video : MFMediaType_Audio);
            type->SetGUID(MF_MT_SUBTYPE, subtype);
            type->SetUINT32(MF_MT_COMPRESSED, 0);
            if (!video) {
                type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,
                                IsEqualGUID(subtype, MFAudioFormat_Float) ? 32 : 16);
            }
            m_types.push_back(type);
        };
        if (video) {
            addType(MFVideoFormat_NV12);
            addType(MFVideoFormat_RGB32);
        } else {
            addType(MFAudioFormat_PCM);
            addType(MFAudioFormat_Float);
        }
        if (!m_types.empty()) m_current = m_types[0];
    }
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(IMFMediaType* type,
                                                   IMFMediaType** ppType) override {
        if (ppType) *ppType = nullptr;
        if (!type) return E_POINTER;
        if (Acceptable(type)) return S_OK;
        if (ppType) {
            std::lock_guard<std::mutex> lock_(m_lock);
            if (m_current) {
                *ppType = m_current.Get();
                (*ppType)->AddRef();
            }
        }
        return MF_E_INVALIDMEDIATYPE;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeCount(DWORD* count) override {
        if (!count) return E_POINTER;
        *count = (DWORD)m_types.size();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeByIndex(DWORD index,
                                                  IMFMediaType** ppType) override {
        if (!ppType) return E_POINTER;
        *ppType = nullptr;
        if (index >= m_types.size()) return MF_E_NO_MORE_TYPES;
        return CloneMediaType(m_types[index].Get(), ppType);
    }
    HRESULT STDMETHODCALLTYPE SetCurrentMediaType(IMFMediaType* type) override {
        if (!type) return E_POINTER;
        if (!Acceptable(type)) return MF_E_INVALIDMEDIATYPE;
        std::lock_guard<std::mutex> lock_(m_lock);
        return CloneMediaType(type, m_current.ReleaseAndGetAddressOf());
    }
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(IMFMediaType** ppType) override {
        if (!ppType) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!m_current) return MF_E_NOT_INITIALIZED;
        return CloneMediaType(m_current.Get(), ppType);
    }
    HRESULT STDMETHODCALLTYPE GetMajorType(GUID* major) override {
        if (!major) return E_POINTER;
        *major = m_video ? MFMediaType_Video : MFMediaType_Audio;
        return S_OK;
    }
    ComPtr<IMFMediaType> CurrentType() {
        std::lock_guard<std::mutex> lock_(m_lock);
        return m_current;
    }
};
HRESULT STDMETHODCALLTYPE CRendererTypeHandler::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IMFMediaTypeHandler)) {
        *ppv = static_cast<IMFMediaTypeHandler*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CRendererTypeHandler::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CRendererTypeHandler::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

struct QueuedSample {
    ComPtr<IMFSample> sample;
    LONGLONG time = 0;
    LONGLONG duration = 0;
};

// Shared bounded queue + clock pacing for both renderers. ProcessSample
// blocks while the queue is full (backpressure for the session pump);
// Flush/Shutdown wake blocked callers.
struct SampleQueue {
    std::mutex lock;
    std::condition_variable cv;
    std::deque<QueuedSample> queue;
    size_t capacity = 10;
    bool flushing = false;
    bool shutdown = false;
    bool eosMarker = false;

    HRESULT Push(IMFSample* sample) {
        QueuedSample item;
        item.sample = ComPtr<IMFSample>(sample);
        item.sample->AddRef();
        LONGLONG time = 0, duration = 0;
        if (SUCCEEDED(sample->GetSampleTime(&time))) item.time = time;
        if (SUCCEEDED(sample->GetSampleDuration(&duration))) item.duration = duration;
        std::unique_lock<std::mutex> lock_(lock);
        cv.wait(lock_, [&] {
            return queue.size() < capacity || flushing || shutdown;
        });
        if (shutdown) return MF_E_SHUTDOWN;
        if (flushing) return MF_E_INVALIDREQUEST;
        queue.push_back(std::move(item));
        cv.notify_all();
        return S_OK;
    }
    void Flush() {
        {
            std::lock_guard<std::mutex> lock_(lock);
            queue.clear();
            eosMarker = false;
            flushing = true;
        }
        cv.notify_all();
        // Give blocked producers a chance to observe the flush, then reopen.
        Sleep(1);
        {
            std::lock_guard<std::mutex> lock_(lock);
            flushing = false;
        }
        cv.notify_all();
    }
    void Shutdown() {
        {
            std::lock_guard<std::mutex> lock_(lock);
            shutdown = true;
            queue.clear();
        }
        cv.notify_all();
    }
};

// ============================================================================
// EVR video renderer
// ============================================================================
class CEvrSink;
class CEvrStreamSink : public IMFStreamSink, public RefCounted {
    CEvrSink* m_sink; // weak; sink owns this stream sink
    ComPtr<CEventQueue> m_queue;
    ComPtr<CRendererTypeHandler> m_handler;
public:
    explicit CEvrStreamSink(CEvrSink* sink);
    void DetachSink() { m_sink = nullptr; }
    CRendererTypeHandler* Handler() { return m_handler.Get(); }
    void QueueSinkEvent(MediaEventType type) {
        m_queue->QueueEventParams(type, GUID_NULL, S_OK, nullptr);
    }
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent** ppEvent) override {
        return m_queue->GetEvent(flags, ppEvent);
    }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* callback,
                                            IUnknown* state) override {
        return m_queue->BeginGetEvent(callback, state);
    }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* result,
                                          IMFMediaEvent** ppEvent) override {
        return m_queue->EndGetEvent(result, ppEvent);
    }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extended,
                                         HRESULT status,
                                         const PROPVARIANT* value) override {
        return m_queue->QueueEventParams(type, extended, status, value);
    }
    HRESULT STDMETHODCALLTYPE GetMediaSink(IMFMediaSink** ppSink) override;
    HRESULT STDMETHODCALLTYPE GetIdentifier(DWORD* id) override {
        if (!id) return E_POINTER;
        *id = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeHandler(IMFMediaTypeHandler** ppHandler) override {
        if (!ppHandler) return E_POINTER;
        *ppHandler = m_handler.Get();
        (*ppHandler)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessSample(IMFSample* sample) override;
    HRESULT STDMETHODCALLTYPE PlaceMarker(MFSTREAMSINK_MARKER_TYPE type,
                                          const PROPVARIANT*,
                                          const PROPVARIANT* context) override;
    HRESULT STDMETHODCALLTYPE Flush() override;
};
HRESULT STDMETHODCALLTYPE CEvrStreamSink::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
        IsEqualGUID(riid, IID_IMFStreamSink)) {
        *ppv = static_cast<IMFStreamSink*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CEvrStreamSink::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CEvrStreamSink::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

class CEvrSink : public IMFMediaSink,
                 public IMFVideoRenderer,
                 public IMFVideoDisplayControl,
                 public IMFGetService,
                 public IMFClockStateSink,
                 public IStarShimRendererStats2,
                 public RefCounted {
    friend class CEvrStreamSink;
    HWND m_hwnd = nullptr;
    bool m_headless = false;
    ComPtr<CEvrStreamSink> m_streamSink;
    ComPtr<IMFPresentationClock> m_clock;
    SampleQueue m_queue;
    std::thread m_thread;
    std::atomic<bool> m_threadStop{false};
    std::atomic<bool> m_shutdown{false};
    std::atomic<UINT64> m_presented{0};
    std::atomic<UINT64> m_dropped{0};
    std::mutex m_lock; // display state + last frame
    MFVideoNormalizedRect m_srcRect{0, 0, 1, 1};
    RECT m_destRect{0, 0, 0, 0};
    bool m_destRectSet = false;
    DWORD m_aspectMode = MFVideoARMode_PreservePicture;
    COLORREF m_borderColor = RGB(0, 0, 0);
    DWORD m_renderPrefs = 0;
    bool m_fullscreen = false;
    LONG_PTR m_savedStyle = 0;
    RECT m_savedRect{0, 0, 0, 0};
    // Last presented frame as top-down BGRA (repaint / GetCurrentImage).
    std::vector<BYTE> m_lastBgra;
    int m_lastWidth = 0, m_lastHeight = 0;
    LONGLONG m_lastTime = 0;
    SwsContext* m_sws = nullptr;
    // D3D11 present state (present thread only, except ResetD3D on window
    // change which is also funnelled through m_lock + thread join points).
    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    IDXGISwapChain* m_swapChain = nullptr;
    ID3D11RenderTargetView* m_rtv = nullptr;
    ID3D11Texture2D* m_texture = nullptr;
    ID3D11ShaderResourceView* m_srv = nullptr;
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_ps = nullptr;
    ID3D11SamplerState* m_sampler = nullptr;
    int m_swapWidth = 0, m_swapHeight = 0;
    int m_textureWidth = 0, m_textureHeight = 0;
    bool m_d3dFailed = false;

    void EnsureThread() {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!m_thread.joinable() && !m_shutdown) {
            m_threadStop = false;
            m_thread = std::thread([this] { SchedulerLoop(); });
        }
    }
    void SchedulerLoop() {
        while (!m_threadStop) {
            QueuedSample item;
            {
                std::unique_lock<std::mutex> lock_(m_queue.lock);
                m_queue.cv.wait_for(lock_, std::chrono::milliseconds(10), [&] {
                    return !m_queue.queue.empty() || m_threadStop ||
                           m_queue.shutdown;
                });
                if (m_threadStop || m_queue.shutdown) break;
                if (m_queue.queue.empty()) continue;
                item = m_queue.queue.front();
            }
            // Pace against the presentation clock when one is running.
            if (m_clock) {
                MFCLOCK_STATE state = MFCLOCK_STATE_STOPPED;
                m_clock->GetState(0, &state);
                if (state == MFCLOCK_STATE_PAUSED) {
                    Sleep(5);
                    continue;
                }
                if (state == MFCLOCK_STATE_RUNNING) {
                    MFTIME now = 0;
                    m_clock->GetTime(&now);
                    if (item.time > now + 20000) { // >2 ms early: wait
                        LONGLONG wait100ns = item.time - now;
                        Sleep((DWORD)std::min<LONGLONG>(wait100ns / 10000, 20));
                        continue;
                    }
                    // Late-frame drop: well behind the clock and a newer
                    // frame is already queued.
                    LONGLONG lateBy = now - item.time;
                    LONGLONG threshold =
                        std::max<LONGLONG>(item.duration * 2, 1000000);
                    std::lock_guard<std::mutex> lock_(m_queue.lock);
                    if (lateBy > threshold && m_queue.queue.size() > 1 &&
                        !m_queue.queue.empty() &&
                        m_queue.queue.front().sample.Get() == item.sample.Get()) {
                        m_queue.queue.pop_front();
                        m_dropped++;
                        m_queue.cv.notify_all();
                        continue;
                    }
                }
            }
            {
                std::lock_guard<std::mutex> lock_(m_queue.lock);
                if (m_queue.queue.empty() ||
                    m_queue.queue.front().sample.Get() != item.sample.Get())
                    continue; // flushed while pacing
                m_queue.queue.pop_front();
                m_queue.cv.notify_all();
            }
            PresentSample(item.sample.Get(), true);
            m_streamSink->QueueSinkEvent(MEStreamSinkRequestSample);
        }
    }
    // Convert a sample to top-down BGRA in m_lastBgra. Caller holds m_lock.
    HRESULT ConvertToBgraLocked(IMFSample* sample) {
        ComPtr<IMFMediaType> type = m_streamSink->Handler()->CurrentType();
        GUID subtype = GUID_NULL;
        int width = 0, height = 0;
        LONG stride = 0;
        if (type) {
            type->GetGUID(MF_MT_SUBTYPE, &subtype);
            UINT64 frameSize = 0;
            if (SUCCEEDED(type->GetUINT64(MF_MT_FRAME_SIZE, &frameSize))) {
                width = (int)(frameSize >> 32);
                height = (int)(frameSize & 0xFFFFFFFF);
            }
            UINT32 strideValue = 0;
            if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &strideValue)))
                stride = (LONG)strideValue;
        }
        if (width <= 0 || height <= 0) return MF_E_INVALIDMEDIATYPE;
        ComPtr<IMFMediaBuffer> buffer;
        HRESULT hr = sample->ConvertToContiguousBuffer(buffer.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        BYTE* src = nullptr; DWORD maxLen = 0, curLen = 0;
        hr = buffer->Lock(&src, &maxLen, &curLen);
        if (FAILED(hr)) return hr;
        AVPixelFormat srcFmt = AV_PIX_FMT_NV12;
        int srcStrides[4] = {width, width, 0, 0};
        const uint8_t* srcPlanes[4] = {src, src + (size_t)width * height,
                                       nullptr, nullptr};
        bool bottomUp = false;
        if (IsEqualGUID(subtype, MFVideoFormat_RGB32) ||
            IsEqualGUID(subtype, MFVideoFormat_ARGB32)) {
            srcFmt = AV_PIX_FMT_BGRA;
            int rowBytes = stride ? std::abs((int)stride) : width * 4;
            bottomUp = stride < 0;
            srcStrides[0] = rowBytes;
            srcPlanes[1] = nullptr;
        } else if (IsEqualGUID(subtype, MFVideoFormat_YV12)) {
            srcFmt = AV_PIX_FMT_YUV420P;
            srcStrides[0] = width; srcStrides[1] = width / 2; srcStrides[2] = width / 2;
            srcPlanes[1] = src + (size_t)width * height + (size_t)width * height / 4;
            srcPlanes[2] = src + (size_t)width * height;
        } else if (IsEqualGUID(subtype, MFVideoFormat_I420) ||
                   IsEqualGUID(subtype, MFVideoFormat_IYUV)) {
            srcFmt = AV_PIX_FMT_YUV420P;
            srcStrides[0] = width; srcStrides[1] = width / 2; srcStrides[2] = width / 2;
            srcPlanes[1] = src + (size_t)width * height;
            srcPlanes[2] = src + (size_t)width * height + (size_t)width * height / 4;
        } else if (IsEqualGUID(subtype, MFVideoFormat_YUY2)) {
            srcFmt = AV_PIX_FMT_YUYV422;
            srcStrides[0] = width * 2; srcPlanes[1] = nullptr;
        } else if (IsEqualGUID(subtype, MFVideoFormat_UYVY)) {
            srcFmt = AV_PIX_FMT_UYVY422;
            srcStrides[0] = width * 2; srcPlanes[1] = nullptr;
        }
        if (stride > 0 && srcFmt == AV_PIX_FMT_NV12) {
            srcStrides[0] = stride;
            srcStrides[1] = stride;
            srcPlanes[1] = src + (size_t)stride * height;
        }
        m_lastBgra.assign((size_t)width * height * 4, 0);
        uint8_t* destPlanes[4] = {m_lastBgra.data(), nullptr, nullptr, nullptr};
        int destStrides[4] = {width * 4, 0, 0, 0};
        const uint8_t* inPlanes[4] = {srcPlanes[0], srcPlanes[1], srcPlanes[2],
                                      srcPlanes[3]};
        int inStrides[4] = {srcStrides[0], srcStrides[1], srcStrides[2],
                            srcStrides[3]};
        if (bottomUp) {
            inPlanes[0] = src + (size_t)srcStrides[0] * (height - 1);
            inStrides[0] = -srcStrides[0];
        }
        m_sws = sws_getCachedContext(m_sws, width, height, srcFmt, width, height,
                                     AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr,
                                     nullptr, nullptr);
        if (!m_sws) { buffer->Unlock(); return E_OUTOFMEMORY; }
        sws_scale(m_sws, inPlanes, inStrides, 0, height, destPlanes, destStrides);
        buffer->Unlock();
        m_lastWidth = width;
        m_lastHeight = height;
        LONGLONG time = 0;
        if (SUCCEEDED(sample->GetSampleTime(&time))) m_lastTime = time;
        return S_OK;
    }
    RECT LetterboxRect(RECT dest, int videoWidth, int videoHeight) {
        if (m_aspectMode == MFVideoARMode_None || videoWidth <= 0 ||
            videoHeight <= 0)
            return dest;
        int destW = dest.right - dest.left;
        int destH = dest.bottom - dest.top;
        if (destW <= 0 || destH <= 0) return dest;
        double videoAspect = (double)videoWidth / videoHeight;
        double destAspect = (double)destW / destH;
        RECT out = dest;
        if (destAspect > videoAspect) {
            int w = (int)(destH * videoAspect);
            out.left = dest.left + (destW - w) / 2;
            out.right = out.left + w;
        } else {
            int h = (int)(destW / videoAspect);
            out.top = dest.top + (destH - h) / 2;
            out.bottom = out.top + h;
        }
        return out;
    }
    void ReleaseD3D() {
        if (m_srv) { m_srv->Release(); m_srv = nullptr; }
        if (m_texture) { m_texture->Release(); m_texture = nullptr; }
        if (m_rtv) { m_rtv->Release(); m_rtv = nullptr; }
        if (m_vs) { m_vs->Release(); m_vs = nullptr; }
        if (m_ps) { m_ps->Release(); m_ps = nullptr; }
        if (m_sampler) { m_sampler->Release(); m_sampler = nullptr; }
        if (m_swapChain) { m_swapChain->Release(); m_swapChain = nullptr; }
        if (m_context) { m_context->Release(); m_context = nullptr; }
        if (m_device) { m_device->Release(); m_device = nullptr; }
        m_swapWidth = m_swapHeight = 0;
        m_textureWidth = m_textureHeight = 0;
    }
    // D3D11 swapchain present of m_lastBgra. Caller holds m_lock.
    bool PresentD3DLocked() {
        if (m_d3dFailed || !m_hwnd || !IsWindow(m_hwnd)) return false;
        RECT client{};
        if (!GetClientRect(m_hwnd, &client)) return false;
        int clientW = client.right - client.left;
        int clientH = client.bottom - client.top;
        if (clientW <= 0 || clientH <= 0) return false;
        if (!m_device) {
            D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0,
                                          D3D_FEATURE_LEVEL_10_0,
                                          D3D_FEATURE_LEVEL_9_3};
            HRESULT hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 3,
                D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
            if (FAILED(hr))
                hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                                       levels, 3, D3D11_SDK_VERSION, &m_device,
                                       nullptr, &m_context);
            if (FAILED(hr)) { m_d3dFailed = true; return false; }
            // Compile the fullscreen-quad shaders via d3dcompiler_47 when
            // present; without it we fall back to GDI present.
            typedef HRESULT(WINAPI * D3DCompileFn)(
                LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR,
                UINT, UINT, void**, void**);
            HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
            D3DCompileFn compile = compiler
                ? (D3DCompileFn)GetProcAddress(compiler, "D3DCompile")
                : nullptr;
            if (!compile) { m_d3dFailed = true; ReleaseD3D(); return false; }
            static const char* kShader =
                "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };"
                "VSOut VSMain(uint id : SV_VertexID) {"
                "  VSOut o; o.uv = float2((id << 1) & 2, id & 2);"
                "  o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);"
                "  return o; }"
                "Texture2D tex : register(t0);"
                "SamplerState samp : register(s0);"
                "float4 PSMain(VSOut i) : SV_Target {"
                "  return tex.Sample(samp, i.uv); }";
            ID3DBlob* vsBlob = nullptr;
            ID3DBlob* psBlob = nullptr;
            // ID3DBlob is declared in d3dcommon.h via d3d11.h.
            HRESULT hrVs = compile(kShader, strlen(kShader), nullptr, nullptr,
                                   nullptr, "VSMain", "vs_4_0", 0, 0,
                                   (void**)&vsBlob, nullptr);
            HRESULT hrPs = compile(kShader, strlen(kShader), nullptr, nullptr,
                                   nullptr, "PSMain", "ps_4_0", 0, 0,
                                   (void**)&psBlob, nullptr);
            if (FAILED(hrVs) || FAILED(hrPs) || !vsBlob || !psBlob) {
                if (vsBlob) vsBlob->Release();
                if (psBlob) psBlob->Release();
                m_d3dFailed = true;
                ReleaseD3D();
                return false;
            }
            m_device->CreateVertexShader(vsBlob->GetBufferPointer(),
                                         vsBlob->GetBufferSize(), nullptr, &m_vs);
            m_device->CreatePixelShader(psBlob->GetBufferPointer(),
                                        psBlob->GetBufferSize(), nullptr, &m_ps);
            vsBlob->Release();
            psBlob->Release();
            D3D11_SAMPLER_DESC samplerDesc{};
            samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            m_device->CreateSamplerState(&samplerDesc, &m_sampler);
            if (!m_vs || !m_ps || !m_sampler) {
                m_d3dFailed = true;
                ReleaseD3D();
                return false;
            }
        }
        if (!m_swapChain || m_swapWidth != clientW || m_swapHeight != clientH) {
            if (m_rtv) { m_rtv->Release(); m_rtv = nullptr; }
            if (m_swapChain) {
                if (FAILED(m_swapChain->ResizeBuffers(0, clientW, clientH,
                                                      DXGI_FORMAT_UNKNOWN, 0))) {
                    m_swapChain->Release();
                    m_swapChain = nullptr;
                }
            }
            if (!m_swapChain) {
                IDXGIDevice* dxgiDevice = nullptr;
                IDXGIAdapter* adapter = nullptr;
                IDXGIFactory2* factory = nullptr;
                bool ok = SUCCEEDED(m_device->QueryInterface(
                              IID_PPV_ARGS(&dxgiDevice))) &&
                          SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) &&
                          SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(&factory)));
                if (ok) {
                    DXGI_SWAP_CHAIN_DESC1 desc{};
                    desc.Width = clientW;
                    desc.Height = clientH;
                    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    desc.SampleDesc.Count = 1;
                    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                    desc.BufferCount = 2;
                    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                    IDXGISwapChain1* swapChain1 = nullptr;
                    ok = SUCCEEDED(factory->CreateSwapChainForHwnd(
                        m_device, m_hwnd, &desc, nullptr, nullptr, &swapChain1));
                    if (ok) m_swapChain = swapChain1;
                }
                if (factory) factory->Release();
                if (adapter) adapter->Release();
                if (dxgiDevice) dxgiDevice->Release();
                if (!m_swapChain) { m_d3dFailed = true; return false; }
            }
            m_swapWidth = clientW;
            m_swapHeight = clientH;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) ||
                !backBuffer)
                return false;
            HRESULT hr = m_device->CreateRenderTargetView(backBuffer, nullptr,
                                                          &m_rtv);
            backBuffer->Release();
            if (FAILED(hr)) return false;
        }
        if (!m_texture || m_textureWidth != m_lastWidth ||
            m_textureHeight != m_lastHeight) {
            if (m_srv) { m_srv->Release(); m_srv = nullptr; }
            if (m_texture) { m_texture->Release(); m_texture = nullptr; }
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = m_lastWidth;
            desc.Height = m_lastHeight;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_texture)) ||
                FAILED(m_device->CreateShaderResourceView(m_texture, nullptr,
                                                          &m_srv)))
                return false;
            m_textureWidth = m_lastWidth;
            m_textureHeight = m_lastHeight;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_texture, 0, D3D11_MAP_WRITE_DISCARD, 0,
                                  &mapped)))
            return false;
        for (int y = 0; y < m_lastHeight; y++)
            memcpy((BYTE*)mapped.pData + (size_t)y * mapped.RowPitch,
                   m_lastBgra.data() + (size_t)y * m_lastWidth * 4,
                   (size_t)m_lastWidth * 4);
        m_context->Unmap(m_texture, 0);

        RECT dest = m_destRectSet ? m_destRect : client;
        RECT letterboxed = LetterboxRect(dest, m_lastWidth, m_lastHeight);
        float clearColor[4] = {GetRValue(m_borderColor) / 255.0f,
                               GetGValue(m_borderColor) / 255.0f,
                               GetBValue(m_borderColor) / 255.0f, 1.0f};
        m_context->ClearRenderTargetView(m_rtv, clearColor);
        D3D11_VIEWPORT viewport{};
        viewport.TopLeftX = (float)letterboxed.left;
        viewport.TopLeftY = (float)letterboxed.top;
        viewport.Width = (float)(letterboxed.right - letterboxed.left);
        viewport.Height = (float)(letterboxed.bottom - letterboxed.top);
        viewport.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &viewport);
        m_context->OMSetRenderTargets(1, &m_rtv, nullptr);
        m_context->VSSetShader(m_vs, nullptr, 0);
        m_context->PSSetShader(m_ps, nullptr, 0);
        m_context->PSSetShaderResources(0, 1, &m_srv);
        m_context->PSSetSamplers(0, 1, &m_sampler);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->IASetInputLayout(nullptr);
        m_context->Draw(3, 0);
        return SUCCEEDED(m_swapChain->Present(1, 0));
    }
    bool PresentGdiLocked() {
        if (!m_hwnd || !IsWindow(m_hwnd) || m_lastBgra.empty()) return false;
        HDC dc = GetDC(m_hwnd);
        if (!dc) return false;
        RECT client{};
        GetClientRect(m_hwnd, &client);
        RECT dest = m_destRectSet ? m_destRect : client;
        RECT letterboxed = LetterboxRect(dest, m_lastWidth, m_lastHeight);
        HBRUSH brush = CreateSolidBrush(m_borderColor);
        FillRect(dc, &client, brush);
        DeleteObject(brush);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = m_lastWidth;
        info.bmiHeader.biHeight = -m_lastHeight; // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        StretchDIBits(dc, letterboxed.left, letterboxed.top,
                      letterboxed.right - letterboxed.left,
                      letterboxed.bottom - letterboxed.top, 0, 0, m_lastWidth,
                      m_lastHeight, m_lastBgra.data(), &info, DIB_RGB_COLORS,
                      SRCCOPY);
        ReleaseDC(m_hwnd, dc);
        return true;
    }
    HRESULT PresentSample(IMFSample* sample, bool countIt) {
        std::lock_guard<std::mutex> lock_(m_lock);
        HRESULT hr = ConvertToBgraLocked(sample);
        if (FAILED(hr)) return hr;
        if (!m_headless && m_hwnd) {
            if (!PresentD3DLocked()) PresentGdiLocked();
        }
        if (countIt) m_presented++;
        return S_OK;
    }
public:
    explicit CEvrSink(HWND hwnd) : m_hwnd(hwnd) {
        m_headless = !hwnd || EnvFlag("STARPLAYER_SHIM_NULL_VIDEO");
        m_queue.capacity = 10;
        m_streamSink = ComPtr<CEvrStreamSink>(new CEvrStreamSink(this));
    }
    ~CEvrSink() {
        Shutdown();
        if (m_sws) sws_freeContext(m_sws);
    }
    SHIM_IUNKNOWN_DECL;
    // IStarShimRendererStats
    UINT64 STDMETHODCALLTYPE GetPresentedCount() override { return m_presented; }
    UINT64 STDMETHODCALLTYPE GetDroppedCount() override { return m_dropped; }
    BOOL STDMETHODCALLTYPE IsNullRenderer() override {
        return m_headless ? TRUE : FALSE;
    }
    LONGLONG STDMETHODCALLTYPE GetLastPresentedTime() override {
        std::lock_guard<std::mutex> lock_(m_lock);
        return m_lastTime;
    }
    // IMFMediaSink
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* characteristics) override {
        if (!characteristics) return E_POINTER;
        *characteristics = MEDIASINK_FIXED_STREAMS | MEDIASINK_CLOCK_REQUIRED;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddStreamSink(DWORD, IMFMediaType*,
                                            IMFStreamSink** ppStreamSink) override {
        if (!ppStreamSink) return E_POINTER;
        return GetStreamSinkByIndex(0, ppStreamSink); // fixed single stream
    }
    HRESULT STDMETHODCALLTYPE RemoveStreamSink(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetStreamSinkCount(DWORD* count) override {
        if (!count) return E_POINTER;
        *count = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkByIndex(DWORD index,
                                                   IMFStreamSink** ppStreamSink) override {
        if (!ppStreamSink) return E_POINTER;
        if (index != 0) return MF_E_INVALIDSTREAMNUMBER;
        *ppStreamSink = m_streamSink.Get();
        (*ppStreamSink)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkById(DWORD id,
                                                IMFStreamSink** ppStreamSink) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        return GetStreamSinkByIndex(0, ppStreamSink);
    }
    HRESULT STDMETHODCALLTYPE SetPresentationClock(IMFPresentationClock* clock) override {
        if (m_clock && m_clock.Get() != clock)
            m_clock->RemoveClockStateSink(this);
        m_clock.Reset();
        if (clock) {
            m_clock = ComPtr<IMFPresentationClock>(clock);
            m_clock->AddRef();
            m_clock->AddClockStateSink(this);
        }
        EnsureThread();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPresentationClock(IMFPresentationClock** ppClock) override {
        if (!ppClock) return E_POINTER;
        *ppClock = m_clock.Get();
        if (*ppClock) (*ppClock)->AddRef();
        return *ppClock ? S_OK : MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        if (m_shutdown.exchange(true)) return S_OK;
        m_threadStop = true;
        m_queue.Shutdown();
        if (m_thread.joinable()) m_thread.join();
        if (m_clock) m_clock->RemoveClockStateSink(this);
        m_clock.Reset();
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            ReleaseD3D();
        }
        if (m_streamSink) m_streamSink->DetachSink();
        return S_OK;
    }
    // IMFVideoRenderer
    HRESULT STDMETHODCALLTYPE InitializeRenderer(IMFTransform* mixer,
                                                 IMFVideoPresenter* presenter) override {
        // Custom mixer/presenter objects are not supported by the shim EVR;
        // the built-in presenter is always used.
        if (mixer || presenter) return E_NOTIMPL;
        return S_OK;
    }
    // IMFClockStateSink (scheduler polls the clock; these just wake it)
    HRESULT STDMETHODCALLTYPE OnClockStart(MFTIME, LONGLONG) override {
        EnsureThread();
        m_streamSink->QueueSinkEvent(MEStreamSinkStarted);
        m_queue.cv.notify_all();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockStop(MFTIME) override {
        m_queue.Flush();
        m_streamSink->QueueSinkEvent(MEStreamSinkStopped);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockPause(MFTIME) override {
        m_streamSink->QueueSinkEvent(MEStreamSinkPaused);
        m_queue.cv.notify_all();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockRestart(MFTIME) override {
        m_streamSink->QueueSinkEvent(MEStreamSinkStarted);
        m_queue.cv.notify_all();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockSetRate(MFTIME, float) override {
        m_queue.cv.notify_all();
        return S_OK;
    }
    // IMFGetService
    HRESULT STDMETHODCALLTYPE GetService(REFGUID service, REFIID riid,
                                         void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualGUID(service, kMrVideoRenderService))
            return QueryInterface(riid, ppv);
        return MF_E_UNSUPPORTED_SERVICE;
    }
    // IMFVideoDisplayControl
    HRESULT STDMETHODCALLTYPE GetNativeVideoSize(SIZE* video, SIZE* arVideo) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (video) { video->cx = m_lastWidth; video->cy = m_lastHeight; }
        if (arVideo) { arVideo->cx = m_lastWidth; arVideo->cy = m_lastHeight; }
        return (m_lastWidth > 0) ? S_OK : MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE GetIdealVideoSize(SIZE* minSize, SIZE* maxSize) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (minSize) { minSize->cx = m_lastWidth / 2; minSize->cy = m_lastHeight / 2; }
        if (maxSize) { maxSize->cx = m_lastWidth * 4; maxSize->cy = m_lastHeight * 4; }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVideoPosition(const MFVideoNormalizedRect* src,
                                               const LPRECT dest) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (src) m_srcRect = *src;
        if (dest) { m_destRect = *dest; m_destRectSet = true; }
        else m_destRectSet = false;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVideoPosition(MFVideoNormalizedRect* src,
                                               LPRECT dest) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (src) *src = m_srcRect;
        if (dest) {
            if (m_destRectSet) *dest = m_destRect;
            else if (m_hwnd) GetClientRect(m_hwnd, dest);
            else *dest = RECT{0, 0, m_lastWidth, m_lastHeight};
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetAspectRatioMode(DWORD mode) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_aspectMode = mode;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAspectRatioMode(DWORD* mode) override {
        if (!mode) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *mode = m_aspectMode;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVideoWindow(HWND hwnd) override {
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            if (m_hwnd != hwnd) {
                ReleaseD3D();
                m_d3dFailed = false;
            }
            m_hwnd = hwnd;
            m_headless = !hwnd || EnvFlag("STARPLAYER_SHIM_NULL_VIDEO");
        }
        return RepaintVideo();
    }
    HRESULT STDMETHODCALLTYPE GetVideoWindow(HWND* hwnd) override {
        if (!hwnd) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *hwnd = m_hwnd;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RepaintVideo() override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_lastBgra.empty() || m_headless || !m_hwnd) return S_OK;
        if (!PresentD3DLocked()) PresentGdiLocked();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentImage(BITMAPINFOHEADER* bih, BYTE** dib,
                                              DWORD* dibSize,
                                              LONGLONG* timestamp) override {
        if (!bih || !dib || !dibSize) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_lastBgra.empty()) return MF_E_NOT_INITIALIZED;
        DWORD imageSize = (DWORD)m_lastBgra.size();
        *dib = (BYTE*)CoTaskMemAlloc(imageSize);
        if (!*dib) return E_OUTOFMEMORY;
        // DIBs are bottom-up BGRA.
        for (int y = 0; y < m_lastHeight; y++)
            memcpy(*dib + (size_t)y * m_lastWidth * 4,
                   m_lastBgra.data() + (size_t)(m_lastHeight - 1 - y) *
                                            m_lastWidth * 4,
                   (size_t)m_lastWidth * 4);
        memset(bih, 0, sizeof(*bih));
        bih->biSize = sizeof(BITMAPINFOHEADER);
        bih->biWidth = m_lastWidth;
        bih->biHeight = m_lastHeight;
        bih->biPlanes = 1;
        bih->biBitCount = 32;
        bih->biCompression = BI_RGB;
        bih->biSizeImage = imageSize;
        *dibSize = imageSize;
        if (timestamp) *timestamp = m_lastTime;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetBorderColor(COLORREF color) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_borderColor = color;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBorderColor(COLORREF* color) override {
        if (!color) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *color = m_borderColor;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetRenderingPrefs(DWORD flags) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_renderPrefs = flags;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRenderingPrefs(DWORD* flags) override {
        if (!flags) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *flags = m_renderPrefs;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFullscreen(BOOL fullscreen) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!m_hwnd || !IsWindow(m_hwnd)) return MF_E_INVALIDREQUEST;
        if (fullscreen && !m_fullscreen) {
            m_savedStyle = GetWindowLongPtrW(m_hwnd, GWL_STYLE);
            GetWindowRect(m_hwnd, &m_savedRect);
            HMONITOR monitor = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            GetMonitorInfoW(monitor, &info);
            SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(m_hwnd, HWND_TOPMOST, info.rcMonitor.left,
                         info.rcMonitor.top,
                         info.rcMonitor.right - info.rcMonitor.left,
                         info.rcMonitor.bottom - info.rcMonitor.top,
                         SWP_FRAMECHANGED);
            m_fullscreen = true;
        } else if (!fullscreen && m_fullscreen) {
            SetWindowLongPtrW(m_hwnd, GWL_STYLE, m_savedStyle);
            SetWindowPos(m_hwnd, HWND_NOTOPMOST, m_savedRect.left, m_savedRect.top,
                         m_savedRect.right - m_savedRect.left,
                         m_savedRect.bottom - m_savedRect.top, SWP_FRAMECHANGED);
            m_fullscreen = false;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFullscreen(BOOL* fullscreen) override {
        if (!fullscreen) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *fullscreen = m_fullscreen ? TRUE : FALSE;
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CEvrSink::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFMediaSink)) {
        *ppv = static_cast<IMFMediaSink*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, kIidVideoRenderer)) {
        *ppv = static_cast<IMFVideoRenderer*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, kIidVideoDisplayControl)) {
        *ppv = static_cast<IMFVideoDisplayControl*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFGetService)) {
        *ppv = static_cast<IMFGetService*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFClockStateSink)) {
        *ppv = static_cast<IMFClockStateSink*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IStarShimRendererStats)) {
        *ppv = static_cast<IStarShimRendererStats*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IStarShimRendererStats2)) {
        *ppv = static_cast<IStarShimRendererStats2*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CEvrSink::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CEvrSink::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

CEvrStreamSink::CEvrStreamSink(CEvrSink* sink)
    : m_sink(sink), m_queue(new CEventQueue()),
      m_handler(new CRendererTypeHandler(true)) {}
HRESULT STDMETHODCALLTYPE CEvrStreamSink::GetMediaSink(IMFMediaSink** ppSink) {
    if (!ppSink) return E_POINTER;
    if (!m_sink) return MF_E_SHUTDOWN;
    *ppSink = static_cast<IMFMediaSink*>(m_sink);
    (*ppSink)->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CEvrStreamSink::ProcessSample(IMFSample* sample) {
    if (!sample) return E_POINTER;
    if (!m_sink) return MF_E_SHUTDOWN;
    m_sink->EnsureThread();
    return m_sink->m_queue.Push(sample);
}
HRESULT STDMETHODCALLTYPE CEvrStreamSink::PlaceMarker(
    MFSTREAMSINK_MARKER_TYPE type, const PROPVARIANT*,
    const PROPVARIANT* context) {
    if (type == MFSTREAMSINK_MARKER_ENDOFSEGMENT && m_sink) {
        std::lock_guard<std::mutex> lock_(m_sink->m_queue.lock);
        m_sink->m_queue.eosMarker = true;
    }
    PROPVARIANT pv; PropVariantInit(&pv);
    if (context) PropVariantCopy(&pv, context);
    m_queue->QueueEventParams(MEStreamSinkMarker, GUID_NULL, S_OK, &pv);
    PropVariantClear(&pv);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CEvrStreamSink::Flush() {
    if (m_sink) m_sink->m_queue.Flush();
    return S_OK;
}

// ============================================================================
// SAR audio renderer (WASAPI shared mode, null-device fallback)
// ============================================================================
class CSarSink;
class CSarStreamSink : public IMFStreamSink, public RefCounted {
    CSarSink* m_sink; // weak; sink owns this stream sink
    ComPtr<CEventQueue> m_queue;
    ComPtr<CRendererTypeHandler> m_handler;
public:
    explicit CSarStreamSink(CSarSink* sink);
    void DetachSink() { m_sink = nullptr; }
    CRendererTypeHandler* Handler() { return m_handler.Get(); }
    void QueueSinkEvent(MediaEventType type) {
        m_queue->QueueEventParams(type, GUID_NULL, S_OK, nullptr);
    }
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags, IMFMediaEvent** ppEvent) override {
        return m_queue->GetEvent(flags, ppEvent);
    }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* callback,
                                            IUnknown* state) override {
        return m_queue->BeginGetEvent(callback, state);
    }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* result,
                                          IMFMediaEvent** ppEvent) override {
        return m_queue->EndGetEvent(result, ppEvent);
    }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extended,
                                         HRESULT status,
                                         const PROPVARIANT* value) override {
        return m_queue->QueueEventParams(type, extended, status, value);
    }
    HRESULT STDMETHODCALLTYPE GetMediaSink(IMFMediaSink** ppSink) override;
    HRESULT STDMETHODCALLTYPE GetIdentifier(DWORD* id) override {
        if (!id) return E_POINTER;
        *id = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeHandler(IMFMediaTypeHandler** ppHandler) override {
        if (!ppHandler) return E_POINTER;
        *ppHandler = m_handler.Get();
        (*ppHandler)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessSample(IMFSample* sample) override;
    HRESULT STDMETHODCALLTYPE PlaceMarker(MFSTREAMSINK_MARKER_TYPE type,
                                          const PROPVARIANT*,
                                          const PROPVARIANT* context) override;
    HRESULT STDMETHODCALLTYPE Flush() override;
};
HRESULT STDMETHODCALLTYPE CSarStreamSink::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
        IsEqualGUID(riid, IID_IMFStreamSink)) {
        *ppv = static_cast<IMFStreamSink*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CSarStreamSink::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CSarStreamSink::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

class CSarSink : public IMFMediaSink,
                 public IMFSimpleAudioVolume,
                 public IMFAudioStreamVolume,
                 public IMFGetService,
                 public IMFClockStateSink,
                 public IStarShimRendererStats2,
                 public RefCounted {
    friend class CSarStreamSink;
    ComPtr<CSarStreamSink> m_streamSink;
    ComPtr<IMFPresentationClock> m_clock;
    SampleQueue m_queue;
    std::thread m_thread;
    std::atomic<bool> m_threadStop{false};
    std::atomic<bool> m_shutdown{false};
    std::atomic<UINT64> m_rendered{0};
    std::atomic<LONGLONG> m_lastTime{0};
    std::mutex m_lock;
    float m_masterVolume = 1.0f;
    bool m_muted = false;
    std::vector<float> m_channelVolumes;
    // WASAPI state (render thread only).
    bool m_nullDevice = false;
    bool m_wasapiTried = false;
    IMMDevice* m_device = nullptr;
    IAudioClient* m_audioClient = nullptr;
    IAudioRenderClient* m_renderClient = nullptr;
    UINT32 m_bufferFrames = 0;
    int m_rate = 0, m_channels = 0, m_bits = 16;
    bool m_float = false;
    std::vector<BYTE> m_pendingPcm; // bytes not yet handed to WASAPI

    void EnsureThread() {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!m_thread.joinable() && !m_shutdown) {
            m_threadStop = false;
            m_thread = std::thread([this] { RenderLoop(); });
        }
    }
    bool InitWasapiLocked() {
        // Called on the render thread with format known.
        if (m_wasapiTried) return !m_nullDevice;
        m_wasapiTried = true;
        m_nullDevice = true;
        if (EnvFlag("STARPLAYER_SHIM_NULL_AUDIO")) return false;
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        (void)hrCo; // RPC_E_CHANGED_MODE is fine; COM is usable either way
        IMMDeviceEnumerator* enumerator = nullptr;
        HRESULT hr = CoCreateInstance(kClsidMmDeviceEnumerator, nullptr,
                                      CLSCTX_ALL, kIidMmDeviceEnumerator,
                                      (void**)&enumerator);
        if (FAILED(hr) || !enumerator) return false;
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &m_device);
        enumerator->Release();
        if (FAILED(hr) || !m_device) return false;
        hr = m_device->Activate(kIidAudioClient, CLSCTX_ALL, nullptr,
                                (void**)&m_audioClient);
        if (FAILED(hr) || !m_audioClient) return false;
        WAVEFORMATEX format{};
        format.wFormatTag = m_float ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
        format.nChannels = (WORD)m_channels;
        format.nSamplesPerSec = (DWORD)m_rate;
        format.wBitsPerSample = (WORD)m_bits;
        format.nBlockAlign = (WORD)(m_channels * m_bits / 8);
        format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
        format.cbSize = 0;
        // Shared mode with PCM autoconversion so any rate/channel layout the
        // topology negotiated is accepted by the endpoint.
        hr = m_audioClient->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
            10000000, 0, &format, nullptr);
        if (FAILED(hr)) return false;
        if (FAILED(m_audioClient->GetBufferSize(&m_bufferFrames))) return false;
        if (FAILED(m_audioClient->GetService(kIidAudioRenderClient,
                                             (void**)&m_renderClient)) ||
            !m_renderClient)
            return false;
        if (FAILED(m_audioClient->Start())) return false;
        m_nullDevice = false;
        return true;
    }
    void ReleaseWasapi() {
        if (m_audioClient) { m_audioClient->Stop(); }
        if (m_renderClient) { m_renderClient->Release(); m_renderClient = nullptr; }
        if (m_audioClient) { m_audioClient->Release(); m_audioClient = nullptr; }
        if (m_device) { m_device->Release(); m_device = nullptr; }
    }
    // Apply volume/mute in place to interleaved PCM16/Float bytes.
    void ApplyVolume(BYTE* data, size_t bytes) {
        float master;
        bool muted;
        std::vector<float> channels;
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            master = m_masterVolume;
            muted = m_muted;
            channels = m_channelVolumes;
        }
        if (!muted && master >= 0.999f && channels.empty()) return;
        int frameBytes = m_channels * (m_bits / 8);
        if (frameBytes <= 0) return;
        size_t frames = bytes / (size_t)frameBytes;
        for (size_t f = 0; f < frames; f++) {
            for (int c = 0; c < m_channels; c++) {
                float gain = muted ? 0.0f : master;
                if (c < (int)channels.size()) gain *= channels[c];
                BYTE* p = data + f * frameBytes + c * (m_bits / 8);
                if (m_float) {
                    float v;
                    memcpy(&v, p, 4);
                    v *= gain;
                    memcpy(p, &v, 4);
                } else {
                    int16_t v;
                    memcpy(&v, p, 2);
                    v = (int16_t)std::max(-32768.0f,
                                          std::min(32767.0f, v * gain));
                    memcpy(p, &v, 2);
                }
            }
        }
    }
    void RenderLoop() {
        while (!m_threadStop) {
            QueuedSample item;
            {
                std::unique_lock<std::mutex> lock_(m_queue.lock);
                m_queue.cv.wait_for(lock_, std::chrono::milliseconds(10), [&] {
                    return !m_queue.queue.empty() || m_threadStop ||
                           m_queue.shutdown;
                });
                if (m_threadStop || m_queue.shutdown) break;
                if (m_queue.queue.empty()) continue;
                item = m_queue.queue.front();
                m_queue.queue.pop_front();
                m_queue.cv.notify_all();
            }
            // Format from the stream sink's current type.
            ComPtr<IMFMediaType> type = m_streamSink->Handler()->CurrentType();
            if (type) {
                GUID subtype = GUID_NULL;
                type->GetGUID(MF_MT_SUBTYPE, &subtype);
                m_float = IsEqualGUID(subtype, MFAudioFormat_Float) != FALSE;
                UINT32 v = 0;
                if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v)
                    m_rate = (int)v;
                if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v)
                    m_channels = (int)v;
                if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &v)) && v)
                    m_bits = (int)v;
            }
            if (!m_rate) m_rate = 48000;
            if (!m_channels) m_channels = 2;
            if (!m_bits) m_bits = m_float ? 32 : 16;

            // Pace null rendering (and WASAPI priming) against the clock:
            // do not run more than ~250 ms ahead of presentation time.
            if (m_clock) {
                for (;;) {
                    if (m_threadStop) return;
                    MFCLOCK_STATE state = MFCLOCK_STATE_STOPPED;
                    m_clock->GetState(0, &state);
                    if (state == MFCLOCK_STATE_PAUSED) { Sleep(5); continue; }
                    if (state != MFCLOCK_STATE_RUNNING) break;
                    MFTIME now = 0;
                    m_clock->GetTime(&now);
                    if (item.time <= now + 2500000) break;
                    Sleep(5);
                }
            }
            ComPtr<IMFMediaBuffer> buffer;
            if (FAILED(item.sample->ConvertToContiguousBuffer(
                    buffer.ReleaseAndGetAddressOf())))
                continue;
            BYTE* src = nullptr; DWORD maxLen = 0, curLen = 0;
            if (FAILED(buffer->Lock(&src, &maxLen, &curLen))) continue;
            m_pendingPcm.insert(m_pendingPcm.end(), src, src + curLen);
            buffer->Unlock();

            if (InitWasapiLocked()) {
                int frameBytes = m_channels * (m_bits / 8);
                while (!m_pendingPcm.empty() && !m_threadStop) {
                    UINT32 padding = 0;
                    if (FAILED(m_audioClient->GetCurrentPadding(&padding)))
                        break;
                    UINT32 available = m_bufferFrames > padding
                                           ? m_bufferFrames - padding
                                           : 0;
                    if (available == 0) { Sleep(2); continue; }
                    UINT32 frames = std::min<UINT32>(
                        available, (UINT32)(m_pendingPcm.size() / frameBytes));
                    if (frames == 0) break;
                    BYTE* dest = nullptr;
                    if (FAILED(m_renderClient->GetBuffer(frames, &dest)) || !dest)
                        break;
                    memcpy(dest, m_pendingPcm.data(), (size_t)frames * frameBytes);
                    ApplyVolume(dest, (size_t)frames * frameBytes);
                    m_renderClient->ReleaseBuffer(frames, 0);
                    m_pendingPcm.erase(m_pendingPcm.begin(),
                                       m_pendingPcm.begin() +
                                           (size_t)frames * frameBytes);
                }
            } else {
                // Null device: samples are counted and discarded, paced by
                // the clock check above.
                ApplyVolume(m_pendingPcm.data(), m_pendingPcm.size());
                m_pendingPcm.clear();
            }
            m_lastTime = item.time;
            m_rendered++;
            m_streamSink->QueueSinkEvent(MEStreamSinkRequestSample);
        }
        ReleaseWasapi();
    }
public:
    CSarSink() {
        m_queue.capacity = 64; // ~seconds of audio packets; clock pacing bounds run-ahead
        m_nullDevice = EnvFlag("STARPLAYER_SHIM_NULL_AUDIO");
        m_streamSink = ComPtr<CSarStreamSink>(new CSarStreamSink(this));
    }
    ~CSarSink() { Shutdown(); }
    SHIM_IUNKNOWN_DECL;
    UINT64 STDMETHODCALLTYPE GetPresentedCount() override { return m_rendered; }
    UINT64 STDMETHODCALLTYPE GetDroppedCount() override { return 0; }
    BOOL STDMETHODCALLTYPE IsNullRenderer() override {
        return (m_nullDevice || !m_wasapiTried) ? TRUE : FALSE;
    }
    LONGLONG STDMETHODCALLTYPE GetLastPresentedTime() override {
        return m_lastTime;
    }
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* characteristics) override {
        if (!characteristics) return E_POINTER;
        *characteristics = MEDIASINK_FIXED_STREAMS | MEDIASINK_CLOCK_REQUIRED;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddStreamSink(DWORD, IMFMediaType*,
                                            IMFStreamSink** ppStreamSink) override {
        if (!ppStreamSink) return E_POINTER;
        return GetStreamSinkByIndex(0, ppStreamSink);
    }
    HRESULT STDMETHODCALLTYPE RemoveStreamSink(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetStreamSinkCount(DWORD* count) override {
        if (!count) return E_POINTER;
        *count = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkByIndex(DWORD index,
                                                   IMFStreamSink** ppStreamSink) override {
        if (!ppStreamSink) return E_POINTER;
        if (index != 0) return MF_E_INVALIDSTREAMNUMBER;
        *ppStreamSink = m_streamSink.Get();
        (*ppStreamSink)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkById(DWORD id,
                                                IMFStreamSink** ppStreamSink) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        return GetStreamSinkByIndex(0, ppStreamSink);
    }
    HRESULT STDMETHODCALLTYPE SetPresentationClock(IMFPresentationClock* clock) override {
        if (m_clock && m_clock.Get() != clock)
            m_clock->RemoveClockStateSink(this);
        m_clock.Reset();
        if (clock) {
            m_clock = ComPtr<IMFPresentationClock>(clock);
            m_clock->AddRef();
            m_clock->AddClockStateSink(this);
        }
        EnsureThread();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPresentationClock(IMFPresentationClock** ppClock) override {
        if (!ppClock) return E_POINTER;
        *ppClock = m_clock.Get();
        if (*ppClock) (*ppClock)->AddRef();
        return *ppClock ? S_OK : MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        if (m_shutdown.exchange(true)) return S_OK;
        m_threadStop = true;
        m_queue.Shutdown();
        if (m_thread.joinable()) m_thread.join();
        if (m_clock) m_clock->RemoveClockStateSink(this);
        m_clock.Reset();
        if (m_streamSink) m_streamSink->DetachSink();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockStart(MFTIME, LONGLONG) override {
        EnsureThread();
        m_streamSink->QueueSinkEvent(MEStreamSinkStarted);
        m_queue.cv.notify_all();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockStop(MFTIME) override {
        m_queue.Flush();
        m_streamSink->QueueSinkEvent(MEStreamSinkStopped);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockPause(MFTIME) override {
        m_streamSink->QueueSinkEvent(MEStreamSinkPaused);
        m_queue.cv.notify_all();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockRestart(MFTIME) override {
        m_streamSink->QueueSinkEvent(MEStreamSinkStarted);
        m_queue.cv.notify_all();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockSetRate(MFTIME, float) override {
        m_queue.cv.notify_all();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetService(REFGUID service, REFIID riid,
                                         void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualGUID(service, MR_POLICY_VOLUME_SERVICE) ||
            IsEqualGUID(service, MR_STREAM_VOLUME_SERVICE) ||
            IsEqualGUID(service, MR_AUDIO_POLICY_SERVICE))
            return QueryInterface(riid, ppv);
        return MF_E_UNSUPPORTED_SERVICE;
    }
    // IMFSimpleAudioVolume
    HRESULT STDMETHODCALLTYPE SetMasterVolume(float level) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_masterVolume = std::min(1.0f, std::max(0.0f, level));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMasterVolume(float* level) override {
        if (!level) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *level = m_masterVolume;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMute(BOOL mute) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_muted = mute != FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMute(BOOL* mute) override {
        if (!mute) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *mute = m_muted ? TRUE : FALSE;
        return S_OK;
    }
    // IMFAudioStreamVolume
    HRESULT STDMETHODCALLTYPE GetChannelCount(UINT32* count) override {
        if (!count) return E_POINTER;
        ComPtr<IMFMediaType> type = m_streamSink->Handler()->CurrentType();
        UINT32 channels = 2;
        if (type) type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        *count = channels ? channels : 2;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetChannelVolume(UINT32 index, float level) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (index >= 64) return E_INVALIDARG;
        if (index >= m_channelVolumes.size())
            m_channelVolumes.resize(index + 1, 1.0f);
        m_channelVolumes[index] = std::min(1.0f, std::max(0.0f, level));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetChannelVolume(UINT32 index, float* level) override {
        if (!level) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *level = index < m_channelVolumes.size() ? m_channelVolumes[index] : 1.0f;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetAllVolumes(UINT32 count, const float* volumes) override {
        if (!volumes) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        m_channelVolumes.assign(volumes, volumes + count);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAllVolumes(UINT32 count, float* volumes) override {
        if (!volumes) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        for (UINT32 i = 0; i < count; i++)
            volumes[i] = i < m_channelVolumes.size() ? m_channelVolumes[i] : 1.0f;
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CSarSink::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFMediaSink)) {
        *ppv = static_cast<IMFMediaSink*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFSimpleAudioVolume)) {
        *ppv = static_cast<IMFSimpleAudioVolume*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFAudioStreamVolume)) {
        *ppv = static_cast<IMFAudioStreamVolume*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFGetService)) {
        *ppv = static_cast<IMFGetService*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFClockStateSink)) {
        *ppv = static_cast<IMFClockStateSink*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IStarShimRendererStats)) {
        *ppv = static_cast<IStarShimRendererStats*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IStarShimRendererStats2)) {
        *ppv = static_cast<IStarShimRendererStats2*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CSarSink::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CSarSink::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

CSarStreamSink::CSarStreamSink(CSarSink* sink)
    : m_sink(sink), m_queue(new CEventQueue()),
      m_handler(new CRendererTypeHandler(false)) {}
HRESULT STDMETHODCALLTYPE CSarStreamSink::GetMediaSink(IMFMediaSink** ppSink) {
    if (!ppSink) return E_POINTER;
    if (!m_sink) return MF_E_SHUTDOWN;
    *ppSink = static_cast<IMFMediaSink*>(m_sink);
    (*ppSink)->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSarStreamSink::ProcessSample(IMFSample* sample) {
    if (!sample) return E_POINTER;
    if (!m_sink) return MF_E_SHUTDOWN;
    m_sink->EnsureThread();
    return m_sink->m_queue.Push(sample);
}
HRESULT STDMETHODCALLTYPE CSarStreamSink::PlaceMarker(
    MFSTREAMSINK_MARKER_TYPE type, const PROPVARIANT*,
    const PROPVARIANT* context) {
    if (type == MFSTREAMSINK_MARKER_ENDOFSEGMENT && m_sink) {
        std::lock_guard<std::mutex> lock_(m_sink->m_queue.lock);
        m_sink->m_queue.eosMarker = true;
    }
    PROPVARIANT pv; PropVariantInit(&pv);
    if (context) PropVariantCopy(&pv, context);
    m_queue->QueueEventParams(MEStreamSinkMarker, GUID_NULL, S_OK, &pv);
    PropVariantClear(&pv);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSarStreamSink::Flush() {
    if (m_sink) m_sink->m_queue.Flush();
    return S_OK;
}

// ============================================================================
// Renderer activates
// ============================================================================
class CRendererActivate : public IMFActivate, public RefCounted {
    AttrStore m_attrs;
    bool m_video;
    HWND m_hwnd = nullptr;
    ComPtr<IUnknown> m_object;
public:
    CRendererActivate(bool video, HWND hwnd) : m_video(video), m_hwnd(hwnd) {}
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    HRESULT STDMETHODCALLTYPE ActivateObject(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (!m_object) {
            if (m_video) {
                ComPtr<CEvrSink> sink(new CEvrSink(m_hwnd));
                m_object = ComPtr<IUnknown>(static_cast<IMFMediaSink*>(sink.Get()));
                m_object->AddRef();
            } else {
                ComPtr<CSarSink> sink(new CSarSink());
                m_object = ComPtr<IUnknown>(static_cast<IMFMediaSink*>(sink.Get()));
                m_object->AddRef();
            }
        }
        return m_object->QueryInterface(riid, ppv);
    }
    HRESULT STDMETHODCALLTYPE ShutdownObject() override {
        if (m_object) {
            ComPtr<IMFMediaSink> sink;
            if (SUCCEEDED(m_object->QueryInterface(
                    IID_IMFMediaSink, (void**)sink.ReleaseAndGetAddressOf())))
                sink->Shutdown();
            m_object.Reset();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DetachObject() override {
        m_object.Reset();
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CRendererActivate::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFActivate)) {
        *ppv = static_cast<IMFActivate*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CRendererActivate::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CRendererActivate::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CRendererActivate)

} // namespace

HRESULT CreateVideoRendererActivate(HWND hwndVideo, IMFActivate** ppActivate) {
    if (!ppActivate) return E_POINTER;
    // A null HWND selects the headless presenter (documented shim
    // extension; stock MF requires a window).
    *ppActivate = new CRendererActivate(true, hwndVideo);
    return S_OK;
}
HRESULT CreateAudioRendererActivate(IMFActivate** ppActivate) {
    if (!ppActivate) return E_POINTER;
    *ppActivate = new CRendererActivate(false, nullptr);
    return S_OK;
}
HRESULT CreateVideoRenderer(REFIID riid, void** ppRenderer) {
    if (!ppRenderer) return E_POINTER;
    *ppRenderer = nullptr;
    ComPtr<CEvrSink> sink(new CEvrSink(nullptr));
    return sink->QueryInterface(riid, ppRenderer);
}
HRESULT CreateAudioRenderer(IMFAttributes* /*attributes*/, IMFMediaSink** ppSink) {
    if (!ppSink) return E_POINTER;
    *ppSink = new CSarSink();
    return S_OK;
}

} // namespace shim
