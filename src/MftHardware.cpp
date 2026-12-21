#include "MftHardware.h"
#include "MfSink.h"
#include "MfEventCompat.h"
using star_mf_compat::StarCreateMediaEvent;
using star_mf_compat::StarCreateAsyncResult;
#include <cstring>
#include <condition_variable>
#include <deque>
#include <thread>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>
}
#include <d3d11.h>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}

// ============================================================================
// Helpers
// ============================================================================
namespace {

constexpr int64_t kHnsPerSecond = 10000000LL;

#define STAR_HW_FOURCC_GUID(a,b,c,d) \
    { (DWORD)((BYTE)(a) | ((BYTE)(b) << 8) | ((BYTE)(c) << 16) | ((BYTE)(d) << 24)), \
      0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} }
const GUID kSubtypeH264 = STAR_HW_FOURCC_GUID('H','2','6','4');
const GUID kSubtypeAvc1 = STAR_HW_FOURCC_GUID('A','V','C','1');
const GUID kSubtypeHevc = STAR_HW_FOURCC_GUID('H','E','V','C');
const GUID kSubtypeHvc1 = STAR_HW_FOURCC_GUID('H','V','C','1');
const GUID kSubtypeHev1 = STAR_HW_FOURCC_GUID('H','E','V','1');
const GUID kSubtypeAv01 = STAR_HW_FOURCC_GUID('A','V','0','1');
const GUID kSubtypeVp90 = STAR_HW_FOURCC_GUID('V','P','9','0');

std::wstring ClsidToString(REFCLSID clsid) {
    wchar_t buf[64];
    StringFromGUID2(clsid, buf, (int)_countof(buf));
    return buf;
}

std::wstring Widen(const char* s) {
    std::wstring out;
    if (s) while (*s) out.push_back((wchar_t)(unsigned char)*s++);
    return out;
}

bool SetRegStr(HKEY root, const std::wstring& key, const wchar_t* name,
               const std::wstring& val) {
    HKEY h = nullptr;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_WRITE, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(h, name, 0, REG_SZ, (const BYTE*)val.c_str(),
                            (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}

// Mirrors MftPerCodec.cpp RegisterFamilyComClass.
void RegisterComClass(REFCLSID clsid, const wchar_t* name,
                      const wchar_t* dllPath) {
    std::wstring clsidStr = ClsidToString(clsid);
    for (const wchar_t* prefix : { L"SOFTWARE\\Classes\\CLSID\\",
                                   L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\" }) {
        std::wstring key = std::wstring(prefix) + clsidStr;
        SetRegStr(HKEY_LOCAL_MACHINE, key, nullptr, name);
        SetRegStr(HKEY_LOCAL_MACHINE, key + L"\\InProcServer32", nullptr, dllPath);
        SetRegStr(HKEY_LOCAL_MACHINE, key + L"\\InProcServer32",
                  L"ThreadingModel", L"Both");
    }
}

void UnregisterComClass(REFCLSID clsid) {
    std::wstring clsidStr = ClsidToString(clsid);
    for (const wchar_t* prefix : { L"SOFTWARE\\Classes\\CLSID\\",
                                   L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\" })
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(prefix) + clsidStr).c_str());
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
        MFSetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, (UINT32)width, (UINT32)height);
        if (subtype == MFVideoFormat_NV12) {
            mt->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)width);
            mt->SetUINT32(MF_MT_SAMPLE_SIZE, (UINT32)(width * height * 3 / 2));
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

bool GetVideoSubtype(IMFMediaType* pType, GUID* pSubtype) {
    GUID major = GUID_NULL;
    if (FAILED(pType->GetGUID(MF_MT_MAJOR_TYPE, &major)) ||
        major != MFMediaType_Video)
        return false;
    return SUCCEEDED(pType->GetGUID(MF_MT_SUBTYPE, pSubtype));
}

// Last decode path actually taken by any hardware decoder instance, for the
// self-test report: 0=none yet, 1=software, 2=hw frame transferred to CPU,
// 3=DXGI surface buffer (zero copy).
std::atomic<int> g_lastDecodeMode{0};

// ============================================================================
// Family / encoder tables
// ============================================================================
struct HwDecoderFamily {
    const wchar_t* key;
    const wchar_t* name;
    const GUID* clsid;
    AVCodecID codecId;
    const char* ffmpegDecoder; // avcodec_find_decoder_by_name probe
    const GUID* subtypes;
    int subtypeCount;
};
const GUID kH264Subtypes[] = { kSubtypeH264, kSubtypeAvc1 };
const GUID kHevcSubtypes[] = { kSubtypeHevc, kSubtypeHvc1, kSubtypeHev1 };
const GUID kAv1Subtypes[]  = { kSubtypeAv01 };
const GUID kVp9Subtypes[]  = { kSubtypeVp90 };
const HwDecoderFamily kHwDecoders[] = {
    { L"h264-hw", L"StarPlayer H.264 Hardware Decoder (Async)",
      &CLSID_StarPlayerHwDecoderH264, AV_CODEC_ID_H264, "h264",
      kH264Subtypes, 2 },
    { L"hevc-hw", L"StarPlayer HEVC Hardware Decoder (Async)",
      &CLSID_StarPlayerHwDecoderHevc, AV_CODEC_ID_HEVC, "hevc",
      kHevcSubtypes, 3 },
    { L"av1-hw", L"StarPlayer AV1 Hardware Decoder (Async)",
      &CLSID_StarPlayerHwDecoderAv1, AV_CODEC_ID_AV1, "av1",
      kAv1Subtypes, 1 },
    { L"vp9-hw", L"StarPlayer VP9 Hardware Decoder (Async)",
      &CLSID_StarPlayerHwDecoderVp9, AV_CODEC_ID_VP9, "vp9",
      kVp9Subtypes, 1 },
};
const wchar_t* kHwEncoderName = L"StarPlayer Hardware Video Encoder (Async)";

// Hardware encoder candidates per codec, in preference order. *_mf is
// deliberately absent and additionally refused by name check below.
struct HwEncoderCandidates {
    AVCodecID codecId;
    GUID subtype;
    const char* names[3];
};
const HwEncoderCandidates kHwEncoderCandidates[] = {
    { AV_CODEC_ID_H264, kSubtypeH264, { "h264_nvenc", "h264_qsv", "h264_amf" } },
    { AV_CODEC_ID_HEVC, kSubtypeHevc, { "hevc_nvenc", "hevc_qsv", "hevc_amf" } },
    { AV_CODEC_ID_AV1,  kSubtypeAv01, { "av1_nvenc",  "av1_qsv",  "av1_amf"  } },
    { AV_CODEC_ID_VP9,  kSubtypeVp90, { "vp9_qsv",    "vp9_amf",  nullptr    } },
};

bool IsRefusedEncoderName(const char* name) {
    if (!name) return true;
    size_t len = strlen(name);
    return len > 3 && strcmp(name + len - 3, "_mf") == 0;
}

const AVCodec* FindHardwareEncoder(AVCodecID codecId) {
    for (const auto& cand : kHwEncoderCandidates) {
        if (cand.codecId != codecId) continue;
        for (const char* name : cand.names) {
            if (!name || IsRefusedEncoderName(name)) continue;
            const AVCodec* codec = avcodec_find_encoder_by_name(name);
            if (codec && !IsRefusedEncoderName(codec->name)) return codec;
        }
        return nullptr;
    }
    return nullptr;
}

bool AnyHardwareEncoder() {
    for (const auto& cand : kHwEncoderCandidates)
        if (FindHardwareEncoder(cand.codecId)) return true;
    return false;
}

AVCodecID HwEncoderSubtypeToCodecId(const GUID& subtype) {
    for (const auto& cand : kHwEncoderCandidates)
        if (subtype == cand.subtype) return cand.codecId;
    if (subtype == kSubtypeAvc1) return AV_CODEC_ID_H264;
    if (subtype == kSubtypeHvc1 || subtype == kSubtypeHev1) return AV_CODEC_ID_HEVC;
    return AV_CODEC_ID_NONE;
}

// ============================================================================
// Own IMFMediaEventQueue (mingw headers do not declare
// MFCreateMediaEventQueue, and an own queue behaves identically under the
// app-local MF shim). Events are own IMFMediaEvent objects (Wine mfplat lacks MFCreateMediaEvent).
// ============================================================================
class CStarEventQueue : public IMFMediaEventQueue {
    LONG m_cRef = 1;
    std::mutex m_lock;
    std::condition_variable m_cv;
    std::deque<ComPtr<IMFMediaEvent>> m_events;
    struct PendingBegin {
        ComPtr<IMFAsyncCallback> callback;
        ComPtr<IUnknown> state;
    };
    std::deque<PendingBegin> m_pending;
    bool m_shutdown = false;

    // Caller holds m_lock. Returns callbacks to invoke outside the lock.
    std::vector<std::pair<ComPtr<IMFAsyncCallback>, ComPtr<IMFAsyncResult>>>
    MatchLocked() {
        std::vector<std::pair<ComPtr<IMFAsyncCallback>, ComPtr<IMFAsyncResult>>> out;
        while (!m_events.empty() && !m_pending.empty()) {
            PendingBegin begin = m_pending.front();
            m_pending.pop_front();
            ComPtr<IMFMediaEvent> event = m_events.front();
            m_events.pop_front();
            ComPtr<IMFAsyncResult> result;
            if (SUCCEEDED(StarCreateAsyncResult(event.Get(), begin.callback.Get(),
                                              begin.state.Get(), &result)))
                out.push_back({ begin.callback, result });
        }
        return out;
    }
    static void InvokeAll(
        std::vector<std::pair<ComPtr<IMFAsyncCallback>, ComPtr<IMFAsyncResult>>>&& calls) {
        for (auto& call : calls) call.first->Invoke(call.second.Get());
    }

public:
    CStarEventQueue() { DllAddRef(); }
    ~CStarEventQueue() { DllRelease(); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEventGenerator) ||
            riid == __uuidof(IMFMediaEventQueue)) {
            *ppv = static_cast<IMFMediaEventQueue*>(this);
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

    IFACEMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override {
        if (!ppEvent) return E_POINTER;
        *ppEvent = nullptr;
        std::unique_lock<std::mutex> lock(m_lock);
        if (dwFlags & MF_EVENT_FLAG_NO_WAIT) {
            if (m_shutdown) return MF_E_SHUTDOWN;
            if (m_events.empty()) return MF_E_NO_EVENTS_AVAILABLE;
        } else {
            m_cv.wait(lock, [&] { return m_shutdown || !m_events.empty(); });
            if (m_events.empty()) return MF_E_SHUTDOWN;
        }
        *ppEvent = m_events.front().Detach();
        m_events.pop_front();
        return S_OK;
    }
    IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback,
                                 IUnknown* punkState) override {
        if (!pCallback) return E_POINTER;
        std::vector<std::pair<ComPtr<IMFAsyncCallback>, ComPtr<IMFAsyncResult>>> calls;
        {
            std::lock_guard<std::mutex> lock(m_lock);
            if (m_shutdown) return MF_E_SHUTDOWN;
            PendingBegin begin;
            begin.callback = pCallback;
            begin.state = punkState;
            m_pending.push_back(begin);
            calls = MatchLocked();
        }
        InvokeAll(std::move(calls));
        return S_OK;
    }
    IFACEMETHODIMP EndGetEvent(IMFAsyncResult* pResult,
                               IMFMediaEvent** ppEvent) override {
        if (!pResult || !ppEvent) return E_POINTER;
        *ppEvent = nullptr;
        ComPtr<IUnknown> object;
        HRESULT hr = pResult->GetObject(&object);
        if (FAILED(hr)) return hr;
        return object->QueryInterface(__uuidof(IMFMediaEvent), (void**)ppEvent);
    }
    IFACEMETHODIMP QueueEvent(IMFMediaEvent* pEvent) override {
        if (!pEvent) return E_POINTER;
        std::vector<std::pair<ComPtr<IMFAsyncCallback>, ComPtr<IMFAsyncResult>>> calls;
        {
            std::lock_guard<std::mutex> lock(m_lock);
            if (m_shutdown) return MF_E_SHUTDOWN;
            m_events.push_back(ComPtr<IMFMediaEvent>(pEvent));
            calls = MatchLocked();
        }
        m_cv.notify_all();
        InvokeAll(std::move(calls));
        return S_OK;
    }
    IFACEMETHODIMP QueueEventParamVar(MediaEventType met, REFGUID guidExtendedType,
                                      HRESULT hrStatus,
                                      const PROPVARIANT* pvValue) override {
        ComPtr<IMFMediaEvent> event;
        HRESULT hr = StarCreateMediaEvent(met, guidExtendedType, hrStatus, pvValue, &event);
        if (FAILED(hr)) return hr;
        return QueueEvent(event.Get());
    }
    IFACEMETHODIMP QueueEventParamUnk(MediaEventType met, REFGUID guidExtendedType,
                                      HRESULT hrStatus, IUnknown* pUnk) override {
        PROPVARIANT var;
        PropVariantInit(&var);
        var.vt = VT_UNKNOWN;
        var.punkVal = pUnk;
        if (pUnk) pUnk->AddRef();
        HRESULT hr = QueueEventParamVar(met, guidExtendedType, hrStatus, &var);
        PropVariantClear(&var);
        return hr;
    }
    IFACEMETHODIMP Shutdown() override {
        {
            std::lock_guard<std::mutex> lock(m_lock);
            m_shutdown = true;
            m_events.clear();
            m_pending.clear();
        }
        m_cv.notify_all();
        return S_OK;
    }
};

// Holds an AVFrame (clone) alive for as long as an IMFSample referencing
// its D3D11 texture lives; attached via IMFSample::SetUnknown.
const GUID kStarFrameHolderGuid =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x5d} };
class CFrameHolder : public IUnknown {
    LONG m_cRef = 1;
    AVFrame* m_frame;
public:
    explicit CFrameHolder(AVFrame* frame) : m_frame(frame) {}
    ~CFrameHolder() { if (m_frame) av_frame_free(&m_frame); }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown)) {
            *ppv = static_cast<IUnknown*>(this);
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
};

// ============================================================================
// Async MFT base: IMFTransform + IMFMediaEventGenerator, worker thread,
// input/output sample queues, NeedInput/HaveOutput bookkeeping.
// Subclasses implement type validation/opening and WorkerProcessSample /
// WorkerDrain, which run on the worker thread under m_codecLock.
// ============================================================================
class CStarAsyncMftBase : public IMFTransform, public IMFMediaEventGenerator {
protected:
    LONG m_cRef = 1;
    std::recursive_mutex m_lock; // queues, types, flags (recursive: event
                                 // callbacks may re-enter ProcessInput)
    std::mutex m_codecLock;   // FFmpeg codec context (worker vs type changes)
    ComPtr<IMFMediaType> m_inputType;
    ComPtr<IMFMediaType> m_outputType;
    ComPtr<IMFAttributes> m_attributes;
    ComPtr<CStarEventQueue> m_eventQueue;

    struct InputItem {
        ComPtr<IMFSample> sample; // null + drain=true is the drain marker
        bool drain = false;
    };
    std::deque<InputItem> m_inQueue;
    std::deque<ComPtr<IMFSample>> m_outQueue;
    std::thread m_worker;
    std::condition_variable_any m_workerCv;
    bool m_workerStop = false;
    bool m_streaming = false;
    bool m_draining = false;
    int m_needInputOutstanding = 0;
    int m_haveOutputOutstanding = 0;
    uint64_t m_generation = 0; // bumped on flush; stale worker output dropped

    static constexpr size_t kMaxInputQueue = 8;
    static constexpr size_t kInputWatermark = 4;

    CStarAsyncMftBase() : m_eventQueue(new CStarEventQueue()) {
        DllAddRef();
        MFCreateAttributes(&m_attributes, 8);
        if (m_attributes) {
            m_attributes->SetUINT32(MF_TRANSFORM_ASYNC, TRUE);
            m_attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, FALSE);
            m_attributes->SetUINT32(MF_SA_D3D11_AWARE, TRUE);
            // Decoder output textures / encoder input textures may be bound
            // as shader resources by the host's video processor/renderer.
            m_attributes->SetUINT32(MF_SA_D3D11_BINDFLAGS,
                                    D3D11_BIND_SHADER_RESOURCE |
                                    D3D11_BIND_DECODER);
        }
        m_worker = std::thread(&CStarAsyncMftBase::WorkerMain, this);
    }
    virtual ~CStarAsyncMftBase() {
        {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            m_workerStop = true;
        }
        m_workerCv.notify_all();
        if (m_worker.joinable()) m_worker.join();
        if (m_eventQueue) m_eventQueue->Shutdown();
        DllRelease();
    }

    bool Unlocked() {
        UINT32 unlock = 0;
        return m_attributes &&
               SUCCEEDED(m_attributes->GetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, &unlock)) &&
               unlock != 0;
    }
    void QueueTransformEvent(MediaEventType type) {
        if (m_eventQueue)
            m_eventQueue->QueueEventParamVar(type, GUID_NULL, S_OK, nullptr);
    }
    // m_lock held.
    void MaybeQueueNeedInputLocked() {
        if (!m_streaming || m_draining || m_workerStop) return;
        if (m_needInputOutstanding > 0) return;
        if (m_inQueue.size() >= kInputWatermark) return;
        if (!m_inputType || !m_outputType) return;
        m_needInputOutstanding++;
        QueueTransformEvent(METransformNeedInput);
    }
    // m_lock held.
    void MaybeQueueHaveOutputLocked() {
        if (m_outQueue.empty() || m_haveOutputOutstanding > 0) return;
        m_haveOutputOutstanding++;
        QueueTransformEvent(METransformHaveOutput);
    }
    // Called by subclass worker code (m_codecLock held, m_lock NOT held).
    void PushOutput(ComPtr<IMFSample> sample, uint64_t generation) {
        std::lock_guard<std::recursive_mutex> lock(m_lock);
        if (generation != m_generation || m_workerStop) return;
        m_outQueue.push_back(std::move(sample));
        MaybeQueueHaveOutputLocked();
    }

    void WorkerMain() {
        for (;;) {
            InputItem item;
            uint64_t generation = 0;
            {
                std::unique_lock<std::recursive_mutex> lock(m_lock);
                m_workerCv.wait(lock, [&] {
                    return m_workerStop || !m_inQueue.empty();
                });
                if (m_workerStop) return;
                item = m_inQueue.front();
                m_inQueue.pop_front();
                generation = m_generation;
                MaybeQueueNeedInputLocked();
            }
            std::lock_guard<std::mutex> codecLock(m_codecLock);
            if (item.drain) {
                WorkerDrain(generation);
                {
                    std::lock_guard<std::recursive_mutex> lock(m_lock);
                    m_draining = false;
                }
                QueueTransformEvent(METransformDrainComplete);
            } else if (item.sample) {
                WorkerProcessSample(item.sample.Get(), generation);
            }
        }
    }

    // Subclass hooks. Validate* run under m_lock. On*TypeSet/OnTypesCleared
    // run WITHOUT m_lock (lock order is m_codecLock -> m_lock, as on the
    // worker thread) and receive type snapshots; they take m_codecLock
    // themselves when touching the codec.
    virtual HRESULT ValidateInputType(IMFMediaType* pType) = 0;
    virtual HRESULT ValidateOutputType(IMFMediaType* pType) = 0;
    virtual HRESULT OnInputTypeSet(IMFMediaType* /*input*/,
                                   IMFMediaType* /*output*/) { return S_OK; }
    virtual HRESULT OnOutputTypeSet(IMFMediaType* /*input*/,
                                    IMFMediaType* /*output*/) { return S_OK; }
    virtual void OnTypesCleared() {}
    virtual HRESULT GetAvailableInputType(DWORD dwIndex, IMFMediaType** ppType) = 0;
    virtual HRESULT GetAvailableOutputType(DWORD dwIndex, IMFMediaType** ppType) = 0;
    virtual DWORD OutputSampleSize() { return 0; }
    virtual void WorkerProcessSample(IMFSample* pSample, uint64_t generation) = 0;
    virtual void WorkerDrain(uint64_t generation) = 0;
    virtual void CodecFlush() {} // m_codecLock held
    virtual HRESULT OnSetD3DManager(IUnknown* /*pManager*/) { return S_OK; }

    static HRESULT CloneMediaType(IMFMediaType* pType, IMFMediaType** ppClone) {
        ComPtr<IMFMediaType> clone;
        HRESULT hr = MFCreateMediaType(&clone);
        if (FAILED(hr)) return hr;
        hr = pType->CopyAllItems(clone.Get());
        if (FAILED(hr)) return hr;
        *ppClone = clone.Detach();
        return S_OK;
    }

public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFTransform)) {
            *ppv = static_cast<IMFTransform*>(this);
        } else if (riid == __uuidof(IMFMediaEventGenerator)) {
            *ppv = static_cast<IMFMediaEventGenerator*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    IFACEMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_cRef);
        if (c == 0) delete this;
        return c;
    }

    // IMFMediaEventGenerator -> own queue.
    IFACEMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override {
        return m_eventQueue->GetEvent(dwFlags, ppEvent);
    }
    IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback,
                                 IUnknown* punkState) override {
        return m_eventQueue->BeginGetEvent(pCallback, punkState);
    }
    IFACEMETHODIMP EndGetEvent(IMFAsyncResult* pResult,
                               IMFMediaEvent** ppEvent) override {
        return m_eventQueue->EndGetEvent(pResult, ppEvent);
    }
    IFACEMETHODIMP QueueEvent(MediaEventType met, REFGUID guidExtendedType,
                              HRESULT hrStatus,
                              const PROPVARIANT* pvValue) override {
        return m_eventQueue->QueueEventParamVar(met, guidExtendedType,
                                                hrStatus, pvValue);
    }

    // IMFTransform plumbing.
    IFACEMETHODIMP GetStreamLimits(DWORD* inMin, DWORD* inMax,
                                   DWORD* outMin, DWORD* outMax) override {
        if (!inMin || !inMax || !outMin || !outMax) return E_POINTER;
        *inMin = *inMax = *outMin = *outMax = 1;
        return S_OK;
    }
    IFACEMETHODIMP GetStreamCount(DWORD* pcIn, DWORD* pcOut) override {
        if (!pcIn || !pcOut) return E_POINTER;
        *pcIn = *pcOut = 1;
        return S_OK;
    }
    IFACEMETHODIMP GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*) override {
        return E_NOTIMPL; // fixed stream ID 0
    }
    IFACEMETHODIMP GetInputStreamInfo(DWORD id,
                                      MFT_INPUT_STREAM_INFO* pInfo) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!pInfo) return E_POINTER;
        ZeroMemory(pInfo, sizeof(*pInfo));
        pInfo->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES |
                         MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
        return S_OK;
    }
    IFACEMETHODIMP GetOutputStreamInfo(DWORD id,
                                       MFT_OUTPUT_STREAM_INFO* pInfo) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!pInfo) return E_POINTER;
        ZeroMemory(pInfo, sizeof(*pInfo));
        pInfo->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES |
                         MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                         MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
        pInfo->cbSize = OutputSampleSize();
        if (pInfo->cbSize > 0)
            pInfo->dwFlags |= MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
        return S_OK;
    }
    IFACEMETHODIMP GetAttributes(IMFAttributes** ppAttributes) override {
        if (!ppAttributes) return E_POINTER;
        *ppAttributes = nullptr;
        if (!m_attributes) return E_OUTOFMEMORY;
        *ppAttributes = m_attributes.Get();
        (*ppAttributes)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetInputStreamAttributes(DWORD, IMFAttributes** pp) override {
        if (pp) *pp = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP GetOutputStreamAttributes(DWORD, IMFAttributes** pp) override {
        if (pp) *pp = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP DeleteInputStream(DWORD) override { return E_NOTIMPL; }
    IFACEMETHODIMP AddInputStreams(DWORD, DWORD*) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetInputAvailableType(DWORD id, DWORD idx,
                                         IMFMediaType** ppType) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!ppType) return E_POINTER;
        *ppType = nullptr;
        std::lock_guard<std::recursive_mutex> lock(m_lock);
        return GetAvailableInputType(idx, ppType);
    }
    IFACEMETHODIMP GetOutputAvailableType(DWORD id, DWORD idx,
                                          IMFMediaType** ppType) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!ppType) return E_POINTER;
        *ppType = nullptr;
        std::lock_guard<std::recursive_mutex> lock(m_lock);
        return GetAvailableOutputType(idx, ppType);
    }
    IFACEMETHODIMP SetInputType(DWORD id, IMFMediaType* pType,
                                DWORD dwFlags) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        ComPtr<IMFMediaType> input, output;
        bool cleared = false;
        {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            if (!pType) {
                if (!(dwFlags & MFT_SET_TYPE_TEST_ONLY)) {
                    m_inputType.Reset();
                    cleared = true;
                }
            } else {
                HRESULT hr = ValidateInputType(pType);
                if (FAILED(hr)) return hr;
                if (dwFlags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
                ComPtr<IMFMediaType> clone;
                hr = CloneMediaType(pType, &clone);
                if (FAILED(hr)) return hr;
                m_inputType = clone;
                input = m_inputType;
                output = m_outputType;
            }
        }
        if (cleared) { OnTypesCleared(); return S_OK; }
        if (!input) return S_OK;
        return OnInputTypeSet(input.Get(), output.Get());
    }
    IFACEMETHODIMP SetOutputType(DWORD id, IMFMediaType* pType,
                                 DWORD dwFlags) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        ComPtr<IMFMediaType> input, output;
        bool cleared = false;
        {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            if (!pType) {
                if (!(dwFlags & MFT_SET_TYPE_TEST_ONLY)) {
                    m_outputType.Reset();
                    cleared = true;
                }
            } else {
                HRESULT hr = ValidateOutputType(pType);
                if (FAILED(hr)) return hr;
                if (dwFlags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
                ComPtr<IMFMediaType> clone;
                hr = CloneMediaType(pType, &clone);
                if (FAILED(hr)) return hr;
                m_outputType = clone;
                input = m_inputType;
                output = m_outputType;
            }
        }
        if (cleared) { OnTypesCleared(); return S_OK; }
        if (!output) return S_OK;
        HRESULT hr = OnOutputTypeSet(input.Get(), output.Get());
        if (SUCCEEDED(hr)) {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            MaybeQueueNeedInputLocked();
        }
        return hr;
    }
    IFACEMETHODIMP GetInputCurrentType(DWORD id, IMFMediaType** ppType) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!ppType) return E_POINTER;
        std::lock_guard<std::recursive_mutex> lock(m_lock);
        if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
        *ppType = m_inputType.Get();
        (*ppType)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetOutputCurrentType(DWORD id, IMFMediaType** ppType) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!ppType) return E_POINTER;
        std::lock_guard<std::recursive_mutex> lock(m_lock);
        if (!m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
        *ppType = m_outputType.Get();
        (*ppType)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetInputStatus(DWORD id, DWORD* pdwFlags) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!pdwFlags) return E_POINTER;
        std::lock_guard<std::recursive_mutex> lock(m_lock);
        *pdwFlags = (m_inQueue.size() < kMaxInputQueue)
                        ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
        return S_OK;
    }
    IFACEMETHODIMP GetOutputStatus(DWORD* pdwFlags) override {
        if (!pdwFlags) return E_POINTER;
        std::lock_guard<std::recursive_mutex> lock(m_lock);
        *pdwFlags = m_outQueue.empty() ? 0 : MFT_OUTPUT_STATUS_SAMPLE_READY;
        return S_OK;
    }
    IFACEMETHODIMP SetOutputBounds(LONGLONG, LONGLONG) override { return E_NOTIMPL; }
    IFACEMETHODIMP ProcessEvent(DWORD, IMFMediaEvent*) override { return E_NOTIMPL; }
    IFACEMETHODIMP ProcessMessage(MFT_MESSAGE_TYPE eMessage,
                                  ULONG_PTR ulParam) override {
        switch (eMessage) {
        case MFT_MESSAGE_SET_D3D_MANAGER:
            return OnSetD3DManager((IUnknown*)ulParam);
        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
        case MFT_MESSAGE_NOTIFY_START_OF_STREAM: {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            m_streaming = true;
            MaybeQueueNeedInputLocked();
            return S_OK;
        }
        case MFT_MESSAGE_NOTIFY_END_STREAMING:
        case MFT_MESSAGE_NOTIFY_END_OF_STREAM: {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            m_streaming = false;
            return S_OK;
        }
        case MFT_MESSAGE_COMMAND_FLUSH: {
            {
                std::lock_guard<std::recursive_mutex> lock(m_lock);
                m_inQueue.clear();
                m_outQueue.clear();
                m_draining = false;
                m_generation++;
            }
            {
                std::lock_guard<std::mutex> codecLock(m_codecLock);
                CodecFlush();
            }
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            MaybeQueueNeedInputLocked();
            return S_OK;
        }
        case MFT_MESSAGE_COMMAND_DRAIN: {
            {
                std::lock_guard<std::recursive_mutex> lock(m_lock);
                if (m_draining) return S_OK;
                m_draining = true;
                InputItem item;
                item.drain = true;
                m_inQueue.push_back(item);
            }
            m_workerCv.notify_all();
            return S_OK;
        }
        default:
            return S_OK; // MARKER and friends: accepted, nothing to do
        }
    }
    IFACEMETHODIMP ProcessInput(DWORD id, IMFSample* pSample, DWORD) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!pSample) return E_POINTER;
        if (!Unlocked()) return MF_E_TRANSFORM_ASYNC_LOCKED;
        {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            if (!m_inputType || !m_outputType)
                return MF_E_TRANSFORM_TYPE_NOT_SET;
            if (m_draining) return MF_E_NOTACCEPTING;
            if (m_inQueue.size() >= kMaxInputQueue) return MF_E_NOTACCEPTING;
            if (m_needInputOutstanding > 0) m_needInputOutstanding--;
            InputItem item;
            item.sample = pSample;
            m_inQueue.push_back(item);
            // Pipeline: ask for the next sample right away while there is
            // room, instead of waiting for the worker to consume this one.
            MaybeQueueNeedInputLocked();
        }
        m_workerCv.notify_all();
        return S_OK;
    }
    IFACEMETHODIMP ProcessOutput(DWORD, DWORD cOutputBufferCount,
                                 MFT_OUTPUT_DATA_BUFFER* pOutputSamples,
                                 DWORD* pdwStatus) override {
        if (!pOutputSamples || !pdwStatus || cOutputBufferCount < 1)
            return E_INVALIDARG;
        *pdwStatus = 0;
        if (!Unlocked()) return MF_E_TRANSFORM_ASYNC_LOCKED;
        std::lock_guard<std::recursive_mutex> lock(m_lock);
        if (m_outQueue.empty()) return MF_E_TRANSFORM_NEED_MORE_INPUT;
        ComPtr<IMFSample> sample = m_outQueue.front();
        m_outQueue.pop_front();
        if (m_haveOutputOutstanding > 0) m_haveOutputOutstanding--;
        // Async MFTs provide the sample; release any caller-supplied one.
        if (pOutputSamples[0].pSample) pOutputSamples[0].pSample->Release();
        pOutputSamples[0].pSample = sample.Detach();
        pOutputSamples[0].dwStatus =
            m_outQueue.empty() ? 0 : MFT_OUTPUT_DATA_BUFFER_INCOMPLETE;
        MaybeQueueHaveOutputLocked();
        return S_OK;
    }
};

// ============================================================================
// Hardware-aware async video decoder (one instance per family CLSID)
// ============================================================================
class CStarHwVideoDecoder : public CStarAsyncMftBase {
    const HwDecoderFamily* m_family;
    AVCodecContext* m_codecCtx = nullptr;
    AVBufferRef* m_hwDeviceCtx = nullptr;
    SwsContext* m_swsCtx = nullptr;
    int m_width = 0, m_height = 0;
    UINT32 m_fpsNum = 30, m_fpsDen = 1;
    bool m_outputRGB32 = false;
    AVPixelFormat m_hwPixFmt = AV_PIX_FMT_NONE;
    bool m_hwDeviceCreated = false;
    bool m_hwFormatChosen = false;
    ComPtr<IMFDXGIDeviceManager> m_dxgiManager;
    ComPtr<ID3D11Device> m_d3d11Device;
    ComPtr<IUnknown> m_d3dManagerUnknown; // IDirect3DDeviceManager9 path

    // m_codecLock held.
    void CloseDecoderLocked() {
        if (m_swsCtx) { sws_freeContext(m_swsCtx); m_swsCtx = nullptr; }
        if (m_codecCtx) avcodec_free_context(&m_codecCtx);
        if (m_hwDeviceCtx) av_buffer_unref(&m_hwDeviceCtx);
        m_hwDeviceCreated = false;
        m_hwFormatChosen = false;
        m_hwPixFmt = AV_PIX_FMT_NONE;
    }

    static AVPixelFormat GetFormatCallback(AVCodecContext* ctx,
                                           const AVPixelFormat* fmts) {
        auto* self = static_cast<CStarHwVideoDecoder*>(ctx->opaque);
        if (self && self->m_hwPixFmt != AV_PIX_FMT_NONE) {
            for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p) {
                if (*p == self->m_hwPixFmt) {
                    self->m_hwFormatChosen = true;
                    return *p;
                }
            }
        }
        // Software fallback: first non-hwaccel format (fmts[0] could be a
        // hw format we did not set up a device for).
        for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p) {
            const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(*p);
            if (desc && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
        }
        return fmts[0];
    }

    // Try to build an FFmpeg hw device context. Preference: the host's
    // D3D11 device (zero-copy output possible), then a private D3D11VA
    // device, then DXVA2. Returns false when no hwaccel is available
    // (Wine, no GPU/driver) -- the caller then decodes in software.
    // m_codecLock held.
    bool CreateHwDeviceLocked() {
        if (m_d3d11Device) {
            AVBufferRef* ref = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
            if (ref) {
                auto* devCtx = (AVHWDeviceContext*)ref->data;
                auto* d3d11 = (AVD3D11VADeviceContext*)devCtx->hwctx;
                d3d11->device = m_d3d11Device.Get();
                d3d11->device->AddRef(); // av_hwdevice uninit releases it
                d3d11->BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DECODER;
                if (av_hwdevice_ctx_init(ref) >= 0) {
                    m_hwDeviceCtx = ref;
                    m_hwPixFmt = AV_PIX_FMT_D3D11;
                    m_hwDeviceCreated = true;
                    return true;
                }
                av_buffer_unref(&ref);
            }
        }
        if (av_hwdevice_ctx_create(&m_hwDeviceCtx, AV_HWDEVICE_TYPE_D3D11VA,
                                   nullptr, nullptr, 0) >= 0) {
            m_hwPixFmt = AV_PIX_FMT_D3D11;
            m_hwDeviceCreated = true;
            return true;
        }
        m_hwDeviceCtx = nullptr;
        if (av_hwdevice_ctx_create(&m_hwDeviceCtx, AV_HWDEVICE_TYPE_DXVA2,
                                   nullptr, nullptr, 0) >= 0) {
            m_hwPixFmt = AV_PIX_FMT_DXVA2_VLD;
            m_hwDeviceCreated = true;
            return true;
        }
        m_hwDeviceCtx = nullptr;
        m_hwPixFmt = AV_PIX_FMT_NONE;
        return false;
    }

    // m_codecLock held.
    bool OpenDecoderLocked(IMFMediaType* inputType) {
        CloseDecoderLocked();
        if (!inputType) return false;
        const AVCodec* codec = avcodec_find_decoder(m_family->codecId);
        if (!codec) return false;

        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(inputType, MF_MT_FRAME_SIZE, &w, &h)) &&
            w > 0 && h > 0) {
            m_width = (int)w;
            m_height = (int)h;
        }
        UINT32 fn = 30, fd = 1;
        if (SUCCEEDED(MFGetAttributeRatio(inputType, MF_MT_FRAME_RATE, &fn, &fd)) &&
            fn > 0 && fd > 0) {
            m_fpsNum = fn;
            m_fpsDen = fd;
        }

        for (int attempt = 0; attempt < 2; attempt++) {
            bool tryHw = (attempt == 0);
            m_codecCtx = avcodec_alloc_context3(codec);
            if (!m_codecCtx) return false;
            m_codecCtx->width = m_width;
            m_codecCtx->height = m_height;
            m_codecCtx->opaque = this;
            UINT32 extraSize = 0;
            const GUID* extraKeys[] = { &MF_MT_MPEG_SEQUENCE_HEADER, &MF_MT_USER_DATA };
            for (const GUID* k : extraKeys) {
                if (SUCCEEDED(inputType->GetBlobSize(*k, &extraSize)) &&
                    extraSize > 0 && extraSize < 1024 * 1024) {
                    m_codecCtx->extradata =
                        (uint8_t*)av_mallocz(extraSize + AV_INPUT_BUFFER_PADDING_SIZE);
                    if (m_codecCtx->extradata) {
                        if (SUCCEEDED(inputType->GetBlob(*k, m_codecCtx->extradata,
                                                         extraSize, &extraSize)))
                            m_codecCtx->extradata_size = (int)extraSize;
                        else
                            av_freep(&m_codecCtx->extradata);
                    }
                    break;
                }
            }
            if (tryHw && CreateHwDeviceLocked()) {
                m_codecCtx->hw_device_ctx = av_buffer_ref(m_hwDeviceCtx);
                m_codecCtx->get_format = &GetFormatCallback;
                m_codecCtx->thread_count = 1; // hwaccel + frame threading is fragile
            } else {
                m_codecCtx->thread_count = 0; // auto (software)
                if (tryHw) attempt = 1;       // no hw device: this IS the sw attempt
            }
            if (avcodec_open2(m_codecCtx, codec, nullptr) >= 0) return true;
            // Open failed (e.g. hwaccel init rejected): retry in software.
            avcodec_free_context(&m_codecCtx);
            if (m_hwDeviceCtx) av_buffer_unref(&m_hwDeviceCtx);
            m_hwDeviceCreated = false;
            m_hwPixFmt = AV_PIX_FMT_NONE;
        }
        return false;
    }

    // Convert one decoded frame to an output sample. m_codecLock held.
    ComPtr<IMFSample> FrameToSample(AVFrame* frame, LONGLONG sampleTime,
                                    LONGLONG sampleDuration) {
        ComPtr<IMFSample> sample;
        if (FAILED(MFCreateSample(&sample))) return nullptr;
        if (frame->width > 0 && frame->height > 0) {
            m_width = frame->width;
            m_height = frame->height;
        }
        LONGLONG outTime = (frame->pts != AV_NOPTS_VALUE) ? frame->pts : sampleTime;
        LONGLONG outDuration = sampleDuration;
        if (outDuration <= 0 && frame->duration > 0) outDuration = frame->duration;
        if (outDuration <= 0)
            outDuration = (LONGLONG)(kHnsPerSecond * m_fpsDen / m_fpsNum);

        // Zero-copy path: D3D11 texture on the host's device.
        if (!m_outputRGB32 && frame->format == AV_PIX_FMT_D3D11 && m_d3d11Device &&
            frame->data[0]) {
            auto* texture = (ID3D11Texture2D*)frame->data[0];
            int index = (int)(intptr_t)frame->data[1];
            ComPtr<ID3D11Device> texDevice;
            texture->GetDevice(&texDevice);
            if (texDevice.Get() == m_d3d11Device.Get()) {
                ComPtr<IMFMediaBuffer> buffer;
                if (SUCCEEDED(MFCreateDXGISurfaceBuffer(
                        __uuidof(ID3D11Texture2D), texture, (UINT)index, FALSE,
                        &buffer))) {
                    // Keep the AVFrame (and its texture-pool slot) alive for
                    // as long as the sample lives.
                    AVFrame* clone = av_frame_clone(frame);
                    if (clone) {
                        ComPtr<CFrameHolder> holder(new CFrameHolder(clone));
                        sample->SetUnknown(kStarFrameHolderGuid, holder.Get());
                    }
                    sample->AddBuffer(buffer.Get());
                    sample->SetSampleTime(outTime);
                    sample->SetSampleDuration(outDuration);
                    g_lastDecodeMode = 3;
                    return sample;
                }
            }
        }

        // CPU path: transfer hw frames to system memory first.
        AVFrame* cpuFrame = frame;
        AVFrame* transferred = nullptr;
        if (frame->hw_frames_ctx || frame->format == AV_PIX_FMT_D3D11 ||
            frame->format == AV_PIX_FMT_DXVA2_VLD) {
            transferred = av_frame_alloc();
            if (!transferred ||
                av_hwframe_transfer_data(transferred, frame, 0) < 0) {
                if (transferred) av_frame_free(&transferred);
                return nullptr; // drop frame rather than emit garbage
            }
            transferred->pts = frame->pts;
            cpuFrame = transferred;
            g_lastDecodeMode = 2;
        } else {
            g_lastDecodeMode = 1;
        }

        AVPixelFormat dstFmt = m_outputRGB32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
        DWORD needed = m_outputRGB32
                           ? (DWORD)(cpuFrame->width * cpuFrame->height * 4)
                           : (DWORD)(cpuFrame->width * cpuFrame->height * 3 / 2);
        ComPtr<IMFMediaBuffer> buffer;
        bool ok = false;
        if (SUCCEEDED(MFCreateMemoryBuffer(needed, &buffer))) {
            BYTE* dst = nullptr;
            DWORD maxLen = 0;
            if (SUCCEEDED(buffer->Lock(&dst, &maxLen, nullptr)) && maxLen >= needed) {
                m_swsCtx = sws_getCachedContext(
                    m_swsCtx, cpuFrame->width, cpuFrame->height,
                    (AVPixelFormat)cpuFrame->format,
                    cpuFrame->width, cpuFrame->height, dstFmt,
                    SWS_BILINEAR, nullptr, nullptr, nullptr);
                if (m_swsCtx) {
                    uint8_t* dstPlanes[4] = {};
                    int dstStrides[4] = {};
                    if (m_outputRGB32) {
                        dstPlanes[0] = dst;
                        dstStrides[0] = cpuFrame->width * 4;
                    } else {
                        dstPlanes[0] = dst;
                        dstPlanes[1] = dst + (size_t)cpuFrame->width * cpuFrame->height;
                        dstStrides[0] = cpuFrame->width;
                        dstStrides[1] = cpuFrame->width;
                    }
                    sws_scale(m_swsCtx, cpuFrame->data, cpuFrame->linesize, 0,
                              cpuFrame->height, dstPlanes, dstStrides);
                    ok = true;
                }
                buffer->Unlock();
                if (ok) buffer->SetCurrentLength(needed);
            } else if (dst) {
                buffer->Unlock();
            }
        }
        if (transferred) av_frame_free(&transferred);
        if (!ok) return nullptr;
        sample->AddBuffer(buffer.Get());
        sample->SetSampleTime(outTime);
        sample->SetSampleDuration(outDuration);
        return sample;
    }

    // m_codecLock held (worker thread).
    void ReceiveFrames(uint64_t generation, LONGLONG sampleTime,
                       LONGLONG sampleDuration) {
        for (;;) {
            AVFrame* frame = av_frame_alloc();
            if (!frame) return;
            if (avcodec_receive_frame(m_codecCtx, frame) != 0) {
                av_frame_free(&frame);
                return;
            }
            ComPtr<IMFSample> sample =
                FrameToSample(frame, sampleTime, sampleDuration);
            av_frame_free(&frame);
            if (sample) PushOutput(sample, generation);
        }
    }

protected:
    HRESULT ValidateInputType(IMFMediaType* pType) override {
        GUID subtype = GUID_NULL;
        if (!GetVideoSubtype(pType, &subtype)) return MF_E_INVALIDMEDIATYPE;
        for (int i = 0; i < m_family->subtypeCount; i++)
            if (subtype == m_family->subtypes[i]) {
                return avcodec_find_decoder(m_family->codecId)
                           ? S_OK : MF_E_INVALIDMEDIATYPE;
            }
        return MF_E_INVALIDMEDIATYPE;
    }
    HRESULT ValidateOutputType(IMFMediaType* pType) override {
        GUID subtype = GUID_NULL;
        if (!GetVideoSubtype(pType, &subtype)) return MF_E_INVALIDMEDIATYPE;
        if (subtype != MFVideoFormat_NV12 && subtype != MFVideoFormat_RGB32)
            return MF_E_INVALIDMEDIATYPE;
        return S_OK;
    }
    HRESULT OnInputTypeSet(IMFMediaType* input, IMFMediaType*) override {
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        return OpenDecoderLocked(input) ? S_OK : MF_E_INVALIDMEDIATYPE;
    }
    HRESULT OnOutputTypeSet(IMFMediaType*, IMFMediaType* output) override {
        GUID subtype = GUID_NULL;
        GetVideoSubtype(output, &subtype);
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        m_outputRGB32 = (subtype == MFVideoFormat_RGB32);
        return S_OK;
    }
    void OnTypesCleared() override {
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        CloseDecoderLocked();
    }
    HRESULT GetAvailableInputType(DWORD dwIndex, IMFMediaType** ppType) override {
        if (dwIndex >= (DWORD)m_family->subtypeCount) return MF_E_NO_MORE_TYPES;
        return MakeVideoType(m_family->subtypes[dwIndex], m_width, m_height,
                             m_fpsNum, m_fpsDen, 0, ppType);
    }
    HRESULT GetAvailableOutputType(DWORD dwIndex, IMFMediaType** ppType) override {
        if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (dwIndex > 1) return MF_E_NO_MORE_TYPES;
        return MakeVideoType(dwIndex == 1 ? MFVideoFormat_RGB32 : MFVideoFormat_NV12,
                             m_width, m_height, m_fpsNum, m_fpsDen, 0, ppType);
    }
    DWORD OutputSampleSize() override {
        if (m_width <= 0 || m_height <= 0) return 0;
        return m_outputRGB32 ? (DWORD)(m_width * m_height * 4)
                             : (DWORD)(m_width * m_height * 3 / 2);
    }
    HRESULT OnSetD3DManager(IUnknown* pManager) override {
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        m_dxgiManager.Reset();
        m_d3d11Device.Reset();
        m_d3dManagerUnknown.Reset();
        if (pManager) {
            ComPtr<IMFDXGIDeviceManager> manager;
            if (SUCCEEDED(pManager->QueryInterface(
                    __uuidof(IMFDXGIDeviceManager), (void**)&manager))) {
                m_dxgiManager = manager;
                HANDLE deviceHandle = nullptr;
                if (SUCCEEDED(manager->OpenDeviceHandle(&deviceHandle)) &&
                    deviceHandle) {
                    ComPtr<ID3D11Device> device;
                    if (SUCCEEDED(manager->GetVideoService(
                            deviceHandle, __uuidof(ID3D11Device), (void**)&device)))
                        m_d3d11Device = device;
                    manager->CloseDeviceHandle(deviceHandle);
                }
            } else {
                // IDirect3DDeviceManager9 (DXVA2): keep it referenced; the
                // DXVA2 hw device is created privately by FFmpeg and frames
                // are transferred to CPU (no D3D9 surface wrapping in MF).
                m_d3dManagerUnknown = pManager;
            }
        }
        // Reopen so hwaccel binds to the (new) device when types are set.
        ComPtr<IMFMediaType> input;
        {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            input = m_inputType;
        }
        if (input) OpenDecoderLocked(input.Get());
        return S_OK;
    }
    void CodecFlush() override {
        if (m_codecCtx) avcodec_flush_buffers(m_codecCtx);
    }
    void WorkerProcessSample(IMFSample* pSample, uint64_t generation) override {
        if (!m_codecCtx) return;
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(pSample->ConvertToContiguousBuffer(&buffer))) return;
        BYTE* data = nullptr;
        DWORD curLen = 0;
        if (FAILED(buffer->Lock(&data, nullptr, &curLen))) return;
        LONGLONG sampleTime = 0, sampleDuration = 0;
        pSample->GetSampleTime(&sampleTime);
        pSample->GetSampleDuration(&sampleDuration);
        AVPacket* pkt = av_packet_alloc();
        if (pkt && av_new_packet(pkt, (int)curLen) == 0) {
            memcpy(pkt->data, data, curLen);
            pkt->pts = sampleTime;
            pkt->dts = sampleTime;
            pkt->duration = sampleDuration;
            UINT32 clean = 0;
            if (SUCCEEDED(pSample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) &&
                clean)
                pkt->flags |= AV_PKT_FLAG_KEY;
            int ret = avcodec_send_packet(m_codecCtx, pkt);
            if (ret == AVERROR(EAGAIN)) {
                ReceiveFrames(generation, sampleTime, sampleDuration);
                avcodec_send_packet(m_codecCtx, pkt);
            }
            ReceiveFrames(generation, sampleTime, sampleDuration);
        }
        if (pkt) av_packet_free(&pkt);
        buffer->Unlock();
    }
    void WorkerDrain(uint64_t generation) override {
        if (!m_codecCtx) return;
        avcodec_send_packet(m_codecCtx, nullptr);
        ReceiveFrames(generation, 0, 0);
    }

public:
    explicit CStarHwVideoDecoder(const HwDecoderFamily* family)
        : m_family(family) {}
    ~CStarHwVideoDecoder() override {
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        CloseDecoderLocked();
    }
};

// ============================================================================
// Hardware async video encoder (*_nvenc / *_qsv / *_amf only)
// ============================================================================
class CStarHwVideoEncoder : public CStarAsyncMftBase {
    AVCodecID m_codecId = AV_CODEC_ID_NONE;
    AVCodecContext* m_codecCtx = nullptr;
    SwsContext* m_swsCtx = nullptr;
    AVFrame* m_frame = nullptr;
    int m_inWidth = 0, m_inHeight = 0;
    int m_outWidth = 0, m_outHeight = 0;
    UINT32 m_fpsNum = 30, m_fpsDen = 1;
    UINT32 m_bitrate = 0;
    bool m_inputRGB32 = false;
    int64_t m_frameIndex = 0;
    ComPtr<IMFMediaType> m_outputTypeSnapshot; // for extradata publication

    // m_codecLock held.
    void CloseEncoderLocked() {
        if (m_frame) av_frame_free(&m_frame);
        if (m_swsCtx) { sws_freeContext(m_swsCtx); m_swsCtx = nullptr; }
        if (m_codecCtx) avcodec_free_context(&m_codecCtx);
        m_frameIndex = 0;
    }

    static AVPixelFormat PickPixFmt(const AVCodec* codec) {
        const void* configs = nullptr;
        if (avcodec_get_supported_config(nullptr, codec,
                                         AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                         &configs, nullptr) < 0 || !configs)
            return AV_PIX_FMT_NV12;
        const AVPixelFormat* fmts = (const AVPixelFormat*)configs;
        AVPixelFormat first = AV_PIX_FMT_NONE;
        bool hasYuv420p = false;
        for (int i = 0; fmts[i] != AV_PIX_FMT_NONE; i++) {
            if (first == AV_PIX_FMT_NONE) first = fmts[i];
            if (fmts[i] == AV_PIX_FMT_NV12) return AV_PIX_FMT_NV12;
            if (fmts[i] == AV_PIX_FMT_YUV420P) hasYuv420p = true;
        }
        if (hasYuv420p) return AV_PIX_FMT_YUV420P;
        return first;
    }

    // m_codecLock held. Opens when both types are known; a hardware encoder
    // that exists in the build but cannot open here (no GPU/driver, Wine)
    // fails the type set cleanly instead of stranding the pipeline.
    HRESULT OpenEncoderLocked(IMFMediaType* input, IMFMediaType* output) {
        CloseEncoderLocked();
        if (!input || !output) return S_OK; // wait for the other type
        GUID inSub = GUID_NULL, outSub = GUID_NULL;
        GetVideoSubtype(input, &inSub);
        GetVideoSubtype(output, &outSub);
        m_inputRGB32 = (inSub == MFVideoFormat_RGB32);
        m_codecId = HwEncoderSubtypeToCodecId(outSub);
        UINT32 w = 0, h = 0;
        MFGetAttributeSize(input, MF_MT_FRAME_SIZE, &w, &h);
        m_inWidth = (int)w; m_inHeight = (int)h;
        m_outWidth = m_inWidth; m_outHeight = m_inHeight;
        if (SUCCEEDED(MFGetAttributeSize(output, MF_MT_FRAME_SIZE, &w, &h)) &&
            w > 0 && h > 0) {
            m_outWidth = (int)w; m_outHeight = (int)h;
        }
        UINT32 fn = 0, fd = 0;
        if (SUCCEEDED(MFGetAttributeRatio(input, MF_MT_FRAME_RATE, &fn, &fd)) &&
            fn > 0 && fd > 0) {
            m_fpsNum = fn; m_fpsDen = fd;
        }
        m_bitrate = 0;
        output->GetUINT32(MF_MT_AVG_BITRATE, &m_bitrate);
        if (m_bitrate == 0) {
            int64_t est = (int64_t)m_outWidth * m_outHeight *
                          (m_fpsNum / std::max<UINT32>(m_fpsDen, 1)) / 10;
            m_bitrate = (UINT32)std::clamp<int64_t>(est, 200000, 50000000);
        }

        const AVCodec* codec = FindHardwareEncoder(m_codecId);
        if (!codec) return MF_E_INVALIDMEDIATYPE;
        m_codecCtx = avcodec_alloc_context3(codec);
        if (!m_codecCtx) return E_OUTOFMEMORY;
        m_codecCtx->width = m_outWidth;
        m_codecCtx->height = m_outHeight;
        m_codecCtx->time_base = AVRational{(int)m_fpsDen, (int)m_fpsNum};
        m_codecCtx->framerate = AVRational{(int)m_fpsNum, (int)m_fpsDen};
        m_codecCtx->bit_rate = m_bitrate;
        m_codecCtx->pix_fmt = PickPixFmt(codec);
        m_codecCtx->gop_size = (int)(m_fpsNum / std::max<UINT32>(m_fpsDen, 1)) * 2;
        if (m_codecCtx->gop_size <= 0) m_codecCtx->gop_size = 60;
        m_codecCtx->max_b_frames = 0; // low latency, no reorder
        m_codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        // Vendor low-latency knobs; unknown options are ignored per vendor.
        av_opt_set(m_codecCtx->priv_data, "preset", "p4", 0);      // nvenc
        av_opt_set(m_codecCtx->priv_data, "tune", "ll", 0);        // nvenc
        av_opt_set(m_codecCtx->priv_data, "quality", "speed", 0);  // amf
        av_opt_set(m_codecCtx->priv_data, "low_power", "0", 0);    // qsv (no-op if absent)

        if (avcodec_open2(m_codecCtx, codec, nullptr) < 0) {
            CloseEncoderLocked();
            return MF_E_INVALIDMEDIATYPE;
        }
        m_frame = av_frame_alloc();
        if (!m_frame) { CloseEncoderLocked(); return E_OUTOFMEMORY; }
        m_frame->format = m_codecCtx->pix_fmt;
        m_frame->width = m_outWidth;
        m_frame->height = m_outHeight;
        if (av_frame_get_buffer(m_frame, 32) < 0) {
            CloseEncoderLocked();
            return E_OUTOFMEMORY;
        }
        // Publish extradata on the stored output type copy.
        m_outputTypeSnapshot = output;
        if (m_codecCtx->extradata && m_codecCtx->extradata_size > 0) {
            std::lock_guard<std::recursive_mutex> lock(m_lock);
            if (m_outputType) {
                m_outputType->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER,
                                      m_codecCtx->extradata,
                                      (UINT32)m_codecCtx->extradata_size);
                m_outputType->SetBlob(MF_MT_USER_DATA, m_codecCtx->extradata,
                                      (UINT32)m_codecCtx->extradata_size);
                m_outputType->SetUINT32(MF_MT_AVG_BITRATE, m_bitrate);
            }
        }
        return S_OK;
    }

    // m_codecLock held (worker thread).
    void ReceivePackets(uint64_t generation) {
        AVPacket* pkt = av_packet_alloc();
        if (!pkt) return;
        while (avcodec_receive_packet(m_codecCtx, pkt) >= 0) {
            ComPtr<IMFSample> sample;
            ComPtr<IMFMediaBuffer> buffer;
            if (SUCCEEDED(MFCreateSample(&sample)) &&
                SUCCEEDED(MFCreateMemoryBuffer((DWORD)std::max(pkt->size, 1),
                                               &buffer))) {
                BYTE* dst = nullptr;
                DWORD maxLen = 0;
                if (SUCCEEDED(buffer->Lock(&dst, &maxLen, nullptr)) &&
                    (int)maxLen >= pkt->size) {
                    memcpy(dst, pkt->data, pkt->size);
                    buffer->Unlock();
                    buffer->SetCurrentLength((DWORD)pkt->size);
                    sample->AddBuffer(buffer.Get());
                    int64_t ts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : pkt->dts;
                    sample->SetSampleTime(
                        ts == AV_NOPTS_VALUE
                            ? 0
                            : av_rescale_q(ts, m_codecCtx->time_base,
                                           AVRational{1, (int)kHnsPerSecond}));
                    sample->SetSampleDuration(
                        pkt->duration > 0
                            ? av_rescale_q(pkt->duration, m_codecCtx->time_base,
                                           AVRational{1, (int)kHnsPerSecond})
                            : (LONGLONG)(kHnsPerSecond * m_fpsDen / m_fpsNum));
                    if (pkt->flags & AV_PKT_FLAG_KEY)
                        sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
                    PushOutput(sample, generation);
                } else if (dst) {
                    buffer->Unlock();
                }
            }
            av_packet_unref(pkt);
        }
        av_packet_free(&pkt);
    }

protected:
    HRESULT ValidateInputType(IMFMediaType* pType) override {
        GUID subtype = GUID_NULL;
        if (!GetVideoSubtype(pType, &subtype)) return MF_E_INVALIDMEDIATYPE;
        if (subtype != MFVideoFormat_NV12 && subtype != MFVideoFormat_RGB32)
            return MF_E_INVALIDMEDIATYPE;
        UINT32 w = 0, h = 0;
        if (FAILED(MFGetAttributeSize(pType, MF_MT_FRAME_SIZE, &w, &h)) ||
            w == 0 || h == 0)
            return MF_E_INVALIDMEDIATYPE;
        return S_OK;
    }
    HRESULT ValidateOutputType(IMFMediaType* pType) override {
        GUID subtype = GUID_NULL;
        if (!GetVideoSubtype(pType, &subtype)) return MF_E_INVALIDMEDIATYPE;
        AVCodecID codecId = HwEncoderSubtypeToCodecId(subtype);
        if (codecId == AV_CODEC_ID_NONE) return MF_E_INVALIDMEDIATYPE;
        if (!FindHardwareEncoder(codecId)) return MF_E_INVALIDMEDIATYPE;
        return S_OK;
    }
    HRESULT OnInputTypeSet(IMFMediaType* input, IMFMediaType* output) override {
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        return OpenEncoderLocked(input, output);
    }
    HRESULT OnOutputTypeSet(IMFMediaType* input, IMFMediaType* output) override {
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        return OpenEncoderLocked(input, output);
    }
    void OnTypesCleared() override {
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        CloseEncoderLocked();
    }
    HRESULT GetAvailableInputType(DWORD dwIndex, IMFMediaType** ppType) override {
        if (dwIndex > 1) return MF_E_NO_MORE_TYPES;
        return MakeVideoType(dwIndex == 0 ? MFVideoFormat_NV12 : MFVideoFormat_RGB32,
                             m_outWidth, m_outHeight, m_fpsNum, m_fpsDen, 0, ppType);
    }
    HRESULT GetAvailableOutputType(DWORD dwIndex, IMFMediaType** ppType) override {
        DWORD seen = 0;
        for (const auto& cand : kHwEncoderCandidates) {
            if (!FindHardwareEncoder(cand.codecId)) continue;
            if (seen == dwIndex)
                return MakeVideoType(cand.subtype, m_inWidth, m_inHeight,
                                     m_fpsNum, m_fpsDen, m_bitrate, ppType);
            seen++;
        }
        return MF_E_NO_MORE_TYPES;
    }
    void CodecFlush() override {
        if (m_codecCtx) avcodec_flush_buffers(m_codecCtx);
    }
    void WorkerProcessSample(IMFSample* pSample, uint64_t generation) override {
        if (!m_codecCtx || !m_frame) return;
        // D3D11-surface input: if the sample buffer is a DXGI surface on a
        // device we can map, MFCreateDXGISurfaceBuffer buffers support
        // Lock() via a staging copy in stock MF; the generic path below
        // (ConvertToContiguousBuffer + Lock) covers that, at copy cost.
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(pSample->ConvertToContiguousBuffer(&buffer))) return;
        BYTE* data = nullptr;
        DWORD curLen = 0;
        if (FAILED(buffer->Lock(&data, nullptr, &curLen))) return;
        AVPixelFormat srcFmt = m_inputRGB32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
        m_swsCtx = sws_getCachedContext(m_swsCtx, m_inWidth, m_inHeight, srcFmt,
                                        m_outWidth, m_outHeight,
                                        (AVPixelFormat)m_frame->format,
                                        SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_swsCtx || av_frame_make_writable(m_frame) < 0) {
            buffer->Unlock();
            return;
        }
        const uint8_t* srcPlanes[4] = {};
        int srcStrides[4] = {};
        if (m_inputRGB32) {
            srcPlanes[0] = data;
            srcStrides[0] = m_inWidth * 4;
        } else {
            srcPlanes[0] = data;
            srcPlanes[1] = data + (size_t)m_inWidth * (size_t)m_inHeight;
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
            ReceivePackets(generation);
            avcodec_send_frame(m_codecCtx, m_frame);
        }
        ReceivePackets(generation);
    }
    void WorkerDrain(uint64_t generation) override {
        if (!m_codecCtx) return;
        avcodec_send_frame(m_codecCtx, nullptr);
        ReceivePackets(generation);
    }

public:
    CStarHwVideoEncoder() = default;
    ~CStarHwVideoEncoder() override {
        std::lock_guard<std::mutex> codecLock(m_codecLock);
        CloseEncoderLocked();
    }
};

} // namespace

// ============================================================================
// Public API
// ============================================================================
HRESULT StarCreateHardwareObject(REFCLSID clsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    for (const auto& fam : kHwDecoders) {
        if (IsEqualGUID(clsid, *fam.clsid)) {
            auto* obj = new (std::nothrow) CStarHwVideoDecoder(&fam);
            if (!obj) return E_OUTOFMEMORY;
            HRESULT hr = obj->QueryInterface(riid, ppv);
            obj->Release();
            return hr;
        }
    }
    if (IsEqualGUID(clsid, CLSID_StarPlayerHwVideoEncoder)) {
        auto* obj = new (std::nothrow) CStarHwVideoEncoder();
        if (!obj) return E_OUTOFMEMORY;
        HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }
    return S_FALSE;
}

HRESULT StarRegisterHardwareMfts(const wchar_t* dllPath, bool enabled,
                                 std::wstring& report) {
    if (!enabled) {
        report += L"hardware MFTs disabled by config, unregistering\r\n";
        return StarUnregisterHardwareMfts(report);
    }
    if (!dllPath || !*dllPath) {
        report += L"StarRegisterHardwareMfts: empty dllPath\r\n";
        return E_INVALIDARG;
    }
    HRESULT firstFailure = S_OK;
    const UINT32 flags = MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE;

    for (const auto& fam : kHwDecoders) {
        std::wstring line = fam.key;
        line += L" (" + ClsidToString(*fam.clsid) + L"): ";
        if (!avcodec_find_decoder_by_name(fam.ffmpegDecoder)) {
            MFTUnregister(*fam.clsid);
            UnregisterComClass(*fam.clsid);
            line += L"no FFmpeg decoder in this build (" +
                    Widen(fam.ffmpegDecoder) + L"), unregistered\r\n";
            report += line;
            continue;
        }
        RegisterComClass(*fam.clsid, fam.name, dllPath);
        std::vector<MFT_REGISTER_TYPE_INFO> inTypes, outTypes;
        for (int i = 0; i < fam.subtypeCount; i++)
            inTypes.push_back({ MFMediaType_Video, fam.subtypes[i] });
        outTypes.push_back({ MFMediaType_Video, MFVideoFormat_NV12 });
        outTypes.push_back({ MFMediaType_Video, MFVideoFormat_RGB32 });
        std::wstring name = fam.name;
        HRESULT hr = MFTRegister(*fam.clsid, MFT_CATEGORY_VIDEO_DECODER,
                                 name.data(), flags,
                                 (UINT32)inTypes.size(), inTypes.data(),
                                 (UINT32)outTypes.size(), outTypes.data(),
                                 nullptr);
        if (SUCCEEDED(hr)) {
            line += L"registered (async+hardware, video decoder)\r\n";
        } else {
            wchar_t buf[64];
            swprintf_s(buf, L"MFTRegister failed 0x%08X\r\n", (unsigned)hr);
            line += buf;
            if (SUCCEEDED(firstFailure)) firstFailure = hr;
        }
        report += line;
    }

    // Hardware encoder: only when at least one *_nvenc/*_qsv/*_amf exists.
    {
        std::wstring line = L"hw-encoder (" +
                            ClsidToString(CLSID_StarPlayerHwVideoEncoder) + L"): ";
        if (!AnyHardwareEncoder()) {
            MFTUnregister(CLSID_StarPlayerHwVideoEncoder);
            UnregisterComClass(CLSID_StarPlayerHwVideoEncoder);
            line += L"no hardware encoder in this FFmpeg build, unregistered\r\n";
            report += line;
        } else {
            RegisterComClass(CLSID_StarPlayerHwVideoEncoder, kHwEncoderName, dllPath);
            std::vector<MFT_REGISTER_TYPE_INFO> inTypes, outTypes;
            inTypes.push_back({ MFMediaType_Video, MFVideoFormat_NV12 });
            inTypes.push_back({ MFMediaType_Video, MFVideoFormat_RGB32 });
            for (const auto& cand : kHwEncoderCandidates)
                if (FindHardwareEncoder(cand.codecId))
                    outTypes.push_back({ MFMediaType_Video, cand.subtype });
            std::wstring name = kHwEncoderName;
            HRESULT hr = MFTRegister(CLSID_StarPlayerHwVideoEncoder,
                                     MFT_CATEGORY_VIDEO_ENCODER, name.data(),
                                     flags, (UINT32)inTypes.size(), inTypes.data(),
                                     (UINT32)outTypes.size(), outTypes.data(),
                                     nullptr);
            if (SUCCEEDED(hr)) {
                line += L"registered (async+hardware, video encoder:";
                for (const auto& cand : kHwEncoderCandidates) {
                    const AVCodec* codec = FindHardwareEncoder(cand.codecId);
                    if (codec) { line += L" "; line += Widen(codec->name); }
                }
                line += L")\r\n";
            } else {
                wchar_t buf[64];
                swprintf_s(buf, L"MFTRegister failed 0x%08X\r\n", (unsigned)hr);
                line += buf;
                if (SUCCEEDED(firstFailure)) firstFailure = hr;
            }
            report += line;
        }
    }
    return firstFailure;
}

HRESULT StarUnregisterHardwareMfts(std::wstring& report) {
    for (const auto& fam : kHwDecoders) {
        MFTUnregister(*fam.clsid);
        UnregisterComClass(*fam.clsid);
        report += fam.key;
        report += L": unregistered\r\n";
    }
    MFTUnregister(CLSID_StarPlayerHwVideoEncoder);
    UnregisterComClass(CLSID_StarPlayerHwVideoEncoder);
    report += L"hw-encoder: unregistered\r\n";
    return S_OK;
}

bool StarLoadHardwareMftEnabled() {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer", 0,
                      KEY_QUERY_VALUE, &h) != ERROR_SUCCESS)
        return true; // default enabled
    DWORD value = 1, size = sizeof(value), type = 0;
    LONG r = RegQueryValueExW(h, L"HardwareMftEnabled", nullptr, &type,
                              (BYTE*)&value, &size);
    RegCloseKey(h);
    if (r != ERROR_SUCCESS || type != REG_DWORD) return true;
    return value != 0;
}

bool StarSaveHardwareMftEnabled(bool enabled) {
    HKEY h = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer", 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &h,
                        nullptr) != ERROR_SUCCESS)
        return false;
    DWORD value = enabled ? 1 : 0;
    LONG r = RegSetValueExW(h, L"HardwareMftEnabled", 0, REG_DWORD,
                            (const BYTE*)&value, sizeof(value));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}

std::wstring StarHardwareMftReport() {
    std::wstring out = L"StarPlayer hardware/async MFTs (enabled=";
    out += StarLoadHardwareMftEnabled() ? L"yes" : L"no";
    out += L", flags=ASYNCMFT|HARDWARE, MF_TRANSFORM_ASYNC=1, "
           L"MF_SA_D3D11_AWARE=1):\r\n";
    for (const auto& fam : kHwDecoders) {
        wchar_t buf[512];
        swprintf_s(buf, L"  %-10s %s decoder=%s ffmpeg=%s\r\n", fam.key,
                   ClsidToString(*fam.clsid).c_str(), fam.name,
                   avcodec_find_decoder_by_name(fam.ffmpegDecoder)
                       ? L"available" : L"MISSING");
        out += buf;
    }
    out += L"  hw-encoder ";
    out += ClsidToString(CLSID_StarPlayerHwVideoEncoder);
    out += L" encoder=";
    out += kHwEncoderName;
    out += L"\r\n    hardware encoders in this FFmpeg build:";
    bool any = false;
    for (const auto& cand : kHwEncoderCandidates) {
        for (const char* name : cand.names) {
            if (!name) continue;
            if (avcodec_find_encoder_by_name(name)) {
                out += L" ";
                out += Widen(name);
                any = true;
            }
        }
    }
    if (!any) out += L" none (encoder MFT not registered)";
    out += L"\r\n    *_mf encoders: refused (would recurse into Media Foundation)\r\n";
    out += StarMediaSinkReport();
    return out;
}

// ============================================================================
// Self-test
// ============================================================================
namespace {

struct SelfTestPacket {
    std::vector<uint8_t> data;
    LONGLONG pts100ns = 0;
    LONGLONG duration100ns = 0;
    bool key = false;
};
struct SelfTestSource {
    std::vector<SelfTestPacket> packets;
    std::vector<uint8_t> extradata;
    int width = 0, height = 0;
    UINT32 fpsNum = 30, fpsDen = 1;
    std::wstring origin;
};

bool LoadTestSampleMp4(SelfTestSource& src) {
    std::vector<std::wstring> candidates;
    candidates.push_back(L"test_sample.mp4");
    wchar_t exePath[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH)) {
        std::wstring dir(exePath);
        size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            dir = dir.substr(0, slash + 1);
            candidates.push_back(dir + L"test_sample.mp4");
            candidates.push_back(dir + L"..\\test_sample.mp4");
        }
    }
    for (const std::wstring& path : candidates) {
        std::string utf8 = WideToUtf8(path);
        AVFormatContext* fmt = nullptr;
        if (avformat_open_input(&fmt, utf8.c_str(), nullptr, nullptr) < 0)
            continue;
        bool ok = false;
        if (avformat_find_stream_info(fmt, nullptr) >= 0) {
            for (unsigned i = 0; i < fmt->nb_streams && !ok; i++) {
                AVStream* stream = fmt->streams[i];
                if (stream->codecpar->codec_id != AV_CODEC_ID_H264) continue;
                src.width = stream->codecpar->width;
                src.height = stream->codecpar->height;
                if (stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0) {
                    src.fpsNum = (UINT32)stream->avg_frame_rate.num;
                    src.fpsDen = (UINT32)stream->avg_frame_rate.den;
                }
                if (stream->codecpar->extradata &&
                    stream->codecpar->extradata_size > 0)
                    src.extradata.assign(
                        stream->codecpar->extradata,
                        stream->codecpar->extradata + stream->codecpar->extradata_size);
                AVPacket* pkt = av_packet_alloc();
                while (pkt && src.packets.size() < 30 &&
                       av_read_frame(fmt, pkt) >= 0) {
                    if (pkt->stream_index == (int)i && pkt->size > 0) {
                        SelfTestPacket packet;
                        packet.data.assign(pkt->data, pkt->data + pkt->size);
                        packet.pts100ns =
                            pkt->pts == AV_NOPTS_VALUE
                                ? (LONGLONG)src.packets.size() * kHnsPerSecond *
                                      src.fpsDen / src.fpsNum
                                : av_rescale_q(pkt->pts, stream->time_base,
                                               AVRational{1, (int)kHnsPerSecond});
                        packet.duration100ns =
                            pkt->duration > 0
                                ? av_rescale_q(pkt->duration, stream->time_base,
                                               AVRational{1, (int)kHnsPerSecond})
                                : (LONGLONG)(kHnsPerSecond * src.fpsDen / src.fpsNum);
                        packet.key = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
                        src.packets.push_back(std::move(packet));
                    }
                    av_packet_unref(pkt);
                }
                if (pkt) av_packet_free(&pkt);
                ok = !src.packets.empty() && src.width > 0 && src.height > 0;
                if (ok) src.origin = L"test_sample.mp4 (" + path + L")";
            }
        }
        avformat_close_input(&fmt);
        if (ok) return true;
        src = SelfTestSource();
    }
    return false;
}

// Fallback packet source: encode synthetic NV12 with a software H.264
// encoder from this FFmpeg build (libx264 / libopenh264; never *_mf).
bool GenerateTestPackets(SelfTestSource& src) {
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) codec = avcodec_find_encoder_by_name("libopenh264");
    if (!codec) return false;
    src.width = 320;
    src.height = 240;
    src.fpsNum = 30;
    src.fpsDen = 1;
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;
    ctx->width = src.width;
    ctx->height = src.height;
    ctx->time_base = AVRational{1, 30};
    ctx->framerate = AVRational{30, 1};
    ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    ctx->bit_rate = 400000;
    ctx->gop_size = 15;
    ctx->max_b_frames = 0;
    ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    av_opt_set(ctx->priv_data, "preset", "veryfast", 0);
    bool ok = avcodec_open2(ctx, codec, nullptr) >= 0;
    AVFrame* frame = ok ? av_frame_alloc() : nullptr;
    if (frame) {
        frame->format = ctx->pix_fmt;
        frame->width = src.width;
        frame->height = src.height;
        ok = av_frame_get_buffer(frame, 32) >= 0;
    } else {
        ok = false;
    }
    AVPacket* pkt = av_packet_alloc();
    auto receive = [&]() {
        while (pkt && avcodec_receive_packet(ctx, pkt) >= 0) {
            SelfTestPacket packet;
            packet.data.assign(pkt->data, pkt->data + pkt->size);
            int64_t ts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
            packet.pts100ns = ts == AV_NOPTS_VALUE
                                  ? 0
                                  : av_rescale_q(ts, ctx->time_base,
                                                 AVRational{1, (int)kHnsPerSecond});
            packet.duration100ns = kHnsPerSecond / 30;
            packet.key = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
            src.packets.push_back(std::move(packet));
            av_packet_unref(pkt);
        }
    };
    for (int i = 0; ok && i < 15; i++) {
        if (av_frame_make_writable(frame) < 0) { ok = false; break; }
        for (int y = 0; y < src.height; y++)
            memset(frame->data[0] + (size_t)y * frame->linesize[0],
                   (uint8_t)(40 + y / 2 + i * 4), src.width);
        for (int plane = 1; plane < 3; plane++)
            for (int y = 0; y < src.height / 2; y++)
                memset(frame->data[plane] + (size_t)y * frame->linesize[plane],
                       plane == 1 ? 90 : 160, src.width / 2);
        frame->pts = i;
        if (avcodec_send_frame(ctx, frame) < 0) { ok = false; break; }
        receive();
    }
    if (ok) {
        avcodec_send_frame(ctx, nullptr);
        receive();
        if (ctx->extradata && ctx->extradata_size > 0)
            src.extradata.assign(ctx->extradata,
                                 ctx->extradata + ctx->extradata_size);
        src.origin = L"FFmpeg software H.264 encoder (";
        src.origin += Widen(codec->name);
        src.origin += L")";
    }
    if (pkt) av_packet_free(&pkt);
    if (frame) av_frame_free(&frame);
    avcodec_free_context(&ctx);
    return ok && !src.packets.empty();
}

ComPtr<IMFSample> MakeSample(const uint8_t* data, size_t size,
                             LONGLONG time, LONGLONG duration, bool key) {
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateSample(&sample)) ||
        FAILED(MFCreateMemoryBuffer((DWORD)std::max<size_t>(size, 1), &buffer)))
        return nullptr;
    BYTE* dst = nullptr;
    DWORD maxLen = 0;
    if (FAILED(buffer->Lock(&dst, &maxLen, nullptr)) || maxLen < size) {
        if (dst) buffer->Unlock();
        return nullptr;
    }
    memcpy(dst, data, size);
    buffer->Unlock();
    buffer->SetCurrentLength((DWORD)size);
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(time);
    if (duration > 0) sample->SetSampleDuration(duration);
    if (key) sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    return sample;
}

std::wstring TempFilePath(const wchar_t* suffix) {
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    wchar_t name[MAX_PATH];
    swprintf_s(name, L"%sstarplayer-hw-selftest-%lu-%lu%s", tempDir,
               (unsigned long)GetCurrentProcessId(),
               (unsigned long)GetTickCount(), suffix);
    return name;
}

// Re-open a muxed file with avformat; returns packet count, fills codec name.
int VerifyMuxedFile(const std::wstring& path, std::wstring& codecName,
                    int& width, int& height) {
    codecName.clear();
    width = height = 0;
    std::string utf8 = WideToUtf8(path);
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, utf8.c_str(), nullptr, nullptr) < 0)
        return -1;
    int packets = 0;
    if (avformat_find_stream_info(fmt, nullptr) >= 0) {
        for (unsigned i = 0; i < fmt->nb_streams; i++) {
            AVCodecParameters* par = fmt->streams[i]->codecpar;
            if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
                const AVCodec* codec = avcodec_find_decoder(par->codec_id);
                codecName = codec ? Widen(codec->name) : L"unknown";
                width = par->width;
                height = par->height;
            }
        }
        AVPacket* pkt = av_packet_alloc();
        while (pkt && av_read_frame(fmt, pkt) >= 0) {
            packets++;
            av_packet_unref(pkt);
        }
        if (pkt) av_packet_free(&pkt);
    }
    avformat_close_input(&fmt);
    return packets;
}

} // namespace

bool StarHardwareSelfTest(std::wstring& report) {
    bool anyFail = false;
    auto line = [&](const wchar_t* verdict, const std::wstring& text) {
        report += L"hw-selftest ";
        report += verdict;
        report += L": ";
        report += text;
        report += L"\r\n";
        if (wcscmp(verdict, L"FAIL") == 0) anyFail = true;
    };

    SelfTestSource src;
    bool havePackets = LoadTestSampleMp4(src) || GenerateTestPackets(src);
    if (!havePackets) {
        line(L"SKIP", L"no test_sample.mp4 and no software H.264 encoder "
                      L"(libx264/libopenh264) in this FFmpeg build");
    } else {
        wchar_t buf[512];
        swprintf_s(buf, L"H.264 packets from %s: %zu packets, %dx%d",
                   src.origin.c_str(), src.packets.size(), src.width, src.height);
        line(L"PASS", buf);

        // --- Async hardware decoder MFT ---
        ComPtr<IMFTransform> transform;
        HRESULT hr = StarCreateHardwareObject(CLSID_StarPlayerHwDecoderH264,
                                              __uuidof(IMFTransform),
                                              (void**)&transform);
        if (FAILED(hr) || !transform) {
            swprintf_s(buf, L"create H264 hw MFT failed 0x%08X", (unsigned)hr);
            line(L"FAIL", buf);
        } else {
            ComPtr<IMFAttributes> attrs;
            UINT32 asyncFlag = 0, d3d11Aware = 0;
            if (SUCCEEDED(transform->GetAttributes(&attrs)) && attrs) {
                attrs->GetUINT32(MF_TRANSFORM_ASYNC, &asyncFlag);
                attrs->GetUINT32(MF_SA_D3D11_AWARE, &d3d11Aware);
            }
            if (asyncFlag == 1 && d3d11Aware == 1)
                line(L"PASS", L"MF_TRANSFORM_ASYNC=1 and MF_SA_D3D11_AWARE=1");
            else {
                swprintf_s(buf, L"attributes async=%u d3d11-aware=%u (want 1/1)",
                           asyncFlag, d3d11Aware);
                line(L"FAIL", buf);
            }
            if (attrs) attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);

            ComPtr<IMFMediaType> inType, outType;
            MakeVideoType(kSubtypeH264, src.width, src.height,
                          src.fpsNum, src.fpsDen, 0, &inType);
            if (!src.extradata.empty()) {
                inType->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, src.extradata.data(),
                                (UINT32)src.extradata.size());
                inType->SetBlob(MF_MT_USER_DATA, src.extradata.data(),
                                (UINT32)src.extradata.size());
            }
            MakeVideoType(MFVideoFormat_NV12, src.width, src.height,
                          src.fpsNum, src.fpsDen, 0, &outType);
            hr = transform->SetInputType(0, inType.Get(), 0);
            if (SUCCEEDED(hr)) hr = transform->SetOutputType(0, outType.Get(), 0);
            ComPtr<IMFMediaEventGenerator> events;
            if (SUCCEEDED(hr))
                hr = transform->QueryInterface(__uuidof(IMFMediaEventGenerator),
                                               (void**)&events);
            if (FAILED(hr) || !events) {
                swprintf_s(buf, L"set types / event generator failed 0x%08X",
                           (unsigned)hr);
                line(L"FAIL", buf);
            } else {
                g_lastDecodeMode = 0;
                transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
                size_t nextPacket = 0;
                int outputs = 0, needInputs = 0, haveOutputs = 0;
                bool drained = false, drainComplete = false, badSample = false;
                DWORD expectedBytes = (DWORD)(src.width * src.height * 3 / 2);
                ULONGLONG deadline = GetTickCount64() + 10000;
                while (GetTickCount64() < deadline && !drainComplete) {
                    ComPtr<IMFMediaEvent> event;
                    HRESULT ehr = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
                    if (ehr == MF_E_NO_EVENTS_AVAILABLE) {
                        Sleep(2);
                        continue;
                    }
                    if (FAILED(ehr) || !event) break;
                    MediaEventType type = MEUnknown;
                    event->GetType(&type);
                    if (type == METransformNeedInput) {
                        needInputs++;
                        if (nextPacket < src.packets.size()) {
                            const SelfTestPacket& pkt = src.packets[nextPacket++];
                            ComPtr<IMFSample> sample = MakeSample(
                                pkt.data.data(), pkt.data.size(), pkt.pts100ns,
                                pkt.duration100ns, pkt.key);
                            if (sample)
                                transform->ProcessInput(0, sample.Get(), 0);
                        } else if (!drained) {
                            drained = true;
                            transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
                        }
                    } else if (type == METransformHaveOutput) {
                        haveOutputs++;
                        for (;;) {
                            MFT_OUTPUT_DATA_BUFFER out = {};
                            DWORD status = 0;
                            HRESULT ohr = transform->ProcessOutput(0, 1, &out, &status);
                            if (FAILED(ohr) || !out.pSample) break;
                            DWORD total = 0;
                            out.pSample->GetTotalLength(&total);
                            if (total != expectedBytes) badSample = true;
                            outputs++;
                            out.pSample->Release();
                            if (!(out.dwStatus & MFT_OUTPUT_DATA_BUFFER_INCOMPLETE))
                                break;
                        }
                    } else if (type == METransformDrainComplete) {
                        drainComplete = true;
                    }
                }
                transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
                const wchar_t* mode =
                    g_lastDecodeMode == 3 ? L"DXGI surface (zero-copy)" :
                    g_lastDecodeMode == 2 ? L"hardware frame transferred to CPU" :
                    g_lastDecodeMode == 1 ? L"software (hwaccel unavailable here)" :
                                            L"none";
                swprintf_s(buf,
                           L"async events need-input=%d have-output=%d "
                           L"drain-complete=%s, decoded %d NV12 samples "
                           L"(%lu bytes each), decode path: %s",
                           needInputs, haveOutputs,
                           drainComplete ? L"yes" : L"no", outputs,
                           (unsigned long)expectedBytes, mode);
                if (outputs > 0 && needInputs > 0 && haveOutputs > 0 &&
                    drainComplete && !badSample)
                    line(L"PASS", buf);
                else
                    line(L"FAIL", buf);
            }
        }

        // --- MKV sink: stream-copy the H.264 packets ---
        {
            std::wstring path = TempFilePath(L".mkv");
            ComPtr<IMFActivate> activate;
            HRESULT hr = StarCreateSinkObject(CLSID_StarPlayerSinkActivate,
                                              __uuidof(IMFActivate),
                                              (void**)&activate);
            ComPtr<IMFMediaSink> sink;
            if (SUCCEEDED(hr) && activate) {
                activate->SetString(STAR_MF_SINK_OUTPUT_URL, path.c_str());
                activate->SetString(STAR_MF_SINK_CONTAINER, L"mkv");
                hr = activate->ActivateObject(__uuidof(IMFMediaSink), (void**)&sink);
            }
            ComPtr<IMFStreamSink> streamSink;
            if (SUCCEEDED(hr) && sink) {
                ComPtr<IMFMediaType> type;
                MakeVideoType(kSubtypeH264, src.width, src.height,
                              src.fpsNum, src.fpsDen, 0, &type);
                if (!src.extradata.empty()) {
                    type->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, src.extradata.data(),
                                  (UINT32)src.extradata.size());
                    type->SetBlob(MF_MT_USER_DATA, src.extradata.data(),
                                  (UINT32)src.extradata.size());
                }
                hr = sink->AddStreamSink(0, type.Get(), &streamSink);
            }
            if (SUCCEEDED(hr) && streamSink) {
                for (const SelfTestPacket& pkt : src.packets) {
                    ComPtr<IMFSample> sample = MakeSample(
                        pkt.data.data(), pkt.data.size(), pkt.pts100ns,
                        pkt.duration100ns, pkt.key);
                    if (sample) hr = streamSink->ProcessSample(sample.Get());
                    if (FAILED(hr)) break;
                }
            }
            ComPtr<IMFFinalizableMediaSink> finalizable;
            if (SUCCEEDED(hr) && sink &&
                SUCCEEDED(sink->QueryInterface(__uuidof(IMFFinalizableMediaSink),
                                               (void**)&finalizable))) {
                hr = finalizable->BeginFinalize(nullptr, nullptr);
                if (SUCCEEDED(hr)) hr = finalizable->EndFinalize(nullptr);
            }
            if (sink) sink->Shutdown();
            std::wstring codecName;
            int vw = 0, vh = 0;
            int packets = SUCCEEDED(hr) ? VerifyMuxedFile(path, codecName, vw, vh) : -1;
            wchar_t buf[512];
            swprintf_s(buf, L"MKV sink stream-copy -> %s %dx%d, %d packets "
                            L"re-opened with avformat (hr=0x%08X)",
                       codecName.empty() ? L"?" : codecName.c_str(), vw, vh,
                       packets, (unsigned)hr);
            line(packets > 0 && vw == src.width && vh == src.height
                     ? L"PASS" : L"FAIL", buf);
            DeleteFileW(path.c_str());
        }
    }

    // --- WebM sink: encode raw NV12 (VP9/VP8 via FFmpeg) ---
    {
        const int w = 320, h = 240, frames = 10;
        std::wstring path = TempFilePath(L".webm");
        ComPtr<IMFMediaSink> sink;
        HRESULT hr = StarCreateSinkObject(CLSID_StarPlayerSinkWebm,
                                          __uuidof(IMFMediaSink), (void**)&sink);
        ComPtr<IMFAttributes> sinkAttrs;
        if (SUCCEEDED(hr) && sink &&
            SUCCEEDED(sink->QueryInterface(__uuidof(IMFAttributes),
                                           (void**)&sinkAttrs)) && sinkAttrs)
            sinkAttrs->SetString(STAR_MF_SINK_OUTPUT_URL, path.c_str());
        ComPtr<IMFStreamSink> streamSink;
        if (SUCCEEDED(hr) && sink) {
            ComPtr<IMFMediaType> type;
            MakeVideoType(MFVideoFormat_NV12, w, h, 30, 1, 0, &type);
            hr = sink->AddStreamSink(0, type.Get(), &streamSink);
        }
        if (SUCCEEDED(hr) && streamSink) {
            std::vector<uint8_t> nv12((size_t)w * h * 3 / 2);
            for (int i = 0; i < frames && SUCCEEDED(hr); i++) {
                memset(nv12.data(), 60 + i * 8, (size_t)w * h);
                memset(nv12.data() + (size_t)w * h, 128, (size_t)w * h / 2);
                ComPtr<IMFSample> sample = MakeSample(
                    nv12.data(), nv12.size(),
                    (LONGLONG)i * kHnsPerSecond / 30, kHnsPerSecond / 30, i == 0);
                if (sample) hr = streamSink->ProcessSample(sample.Get());
            }
        }
        ComPtr<IMFFinalizableMediaSink> finalizable;
        if (SUCCEEDED(hr) && sink &&
            SUCCEEDED(sink->QueryInterface(__uuidof(IMFFinalizableMediaSink),
                                           (void**)&finalizable))) {
            hr = finalizable->BeginFinalize(nullptr, nullptr);
            if (SUCCEEDED(hr)) hr = finalizable->EndFinalize(nullptr);
        }
        if (sink) sink->Shutdown();
        std::wstring codecName;
        int vw = 0, vh = 0;
        int packets = SUCCEEDED(hr) ? VerifyMuxedFile(path, codecName, vw, vh) : -1;
        wchar_t buf[512];
        swprintf_s(buf, L"WebM sink NV12 encode -> %s %dx%d, %d packets "
                        L"re-opened with avformat (hr=0x%08X)",
                   codecName.empty() ? L"?" : codecName.c_str(), vw, vh,
                   packets, (unsigned)hr);
        if (packets > 0 && vw == w && vh == h)
            line(L"PASS", buf);
        else if (hr == MF_E_INVALIDMEDIATYPE)
            line(L"SKIP", std::wstring(buf) +
                              L" (no VP9/VP8 encoder in this FFmpeg build)");
        else
            line(L"FAIL", buf);
        DeleteFileW(path.c_str());
    }

    return !anyFail;
}
