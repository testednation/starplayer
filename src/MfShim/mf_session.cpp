// StarPlayer app-local MF shim -- media session / topology / clock.
// See mf_session.h. Linked into mf.dll only; GUID constants come from
// mfshim_common.cpp (INITGUID there), never define INITGUID here.
#include "mf_session.h"
#include "mf_evr.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <cstring>
#include <thread>

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/opt.h>
}

#ifndef PRESENTATION_CURRENT_POSITION
#define PRESENTATION_CURRENT_POSITION ((LONGLONG)0x7FFFFFFFFFFFFFFF)
#endif

namespace shim {

const IID IID_IStarShimRendererStats =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x11} };
const IID IID_IStarShimRendererStats2 =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x12} };
// Real MF IIDs for the sequencer interfaces (mingw mfidl.h does not
// define them; see mf_session.h).
const IID IID_IStarSequencerSource =
    { 0x197cd219, 0x19cb, 0x4de1, {0xa6, 0x4c, 0xac, 0xf2, 0xed, 0xcb, 0xe5, 0x9e} };
const IID IID_IStarMediaSourceTopologyProvider =
    { 0x0e1d6009, 0xc9f3, 0x442d, {0x8c, 0x51, 0xa4, 0x2d, 0x2d, 0x49, 0x45, 0x2f} };
const IID IID_IStarMediaSourcePresentationProvider =
    { 0x0e1d600a, 0xc9f3, 0x442d, {0x8c, 0x51, 0xa4, 0x2d, 0x2d, 0x49, 0x45, 0x2f} };

MFTIME SystemTime100ns() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return f;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (freq.QuadPart == 0) return (MFTIME)GetTickCount64() * 10000;
    return (MFTIME)((now.QuadPart / freq.QuadPart) * 10000000 +
                    (now.QuadPart % freq.QuadPart) * 10000000 / freq.QuadPart);
}

namespace {

// MF_TOPOLOGY_STATUS values (mfidl.h in newer SDKs; mingw may lack them).
constexpr UINT32 kTopoStatusReady = 100;
constexpr UINT32 kTopoStatusStartedSource = 200;
constexpr UINT32 kTopoStatusEnded = 500;

HRESULT QueueSessionEvent(CEventQueue* queue, MediaEventType type,
                          const PROPVARIANT* value = nullptr) {
    return queue->QueueEventParams(type, GUID_NULL, S_OK, value);
}
HRESULT QueueSessionEventU32(CEventQueue* queue, MediaEventType type, UINT32 v) {
    PROPVARIANT pv; PropVariantInit(&pv);
    pv.vt = VT_UI4; pv.ulVal = v;
    return QueueSessionEvent(queue, type, &pv);
}
HRESULT QueueSessionEventI8(CEventQueue* queue, MediaEventType type, LONGLONG v) {
    PROPVARIANT pv; PropVariantInit(&pv);
    pv.vt = VT_I8; pv.hVal.QuadPart = v;
    return QueueSessionEvent(queue, type, &pv);
}

bool GetTypeGuid(IMFMediaType* type, REFGUID key, GUID& out) {
    return type && SUCCEEDED(type->GetGUID(key, &out));
}
bool TypeMajorSubtype(IMFMediaType* type, GUID& major, GUID& subtype) {
    return GetTypeGuid(type, MF_MT_MAJOR_TYPE, major) &&
           GetTypeGuid(type, MF_MT_SUBTYPE, subtype);
}

// ============================================================================
// Presentation clock + system time source
// ============================================================================
class CSystemTimeSource : public IMFPresentationTimeSource, public RefCounted {
public:
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetClockCharacteristics(DWORD* caps) override {
        if (!caps) return E_POINTER;
        *caps = MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ |
                MFCLOCK_CHARACTERISTICS_FLAG_ALWAYS_RUNNING |
                MFCLOCK_CHARACTERISTICS_FLAG_IS_SYSTEM_CLOCK;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCorrelatedTime(DWORD, LONGLONG* clockTime,
                                                MFTIME* systemTime) override {
        if (!clockTime || !systemTime) return E_POINTER;
        *systemTime = SystemTime100ns();
        *clockTime = *systemTime;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetContinuityKey(DWORD* key) override {
        if (!key) return E_POINTER;
        *key = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetState(DWORD, MFCLOCK_STATE* state) override {
        if (!state) return E_POINTER;
        *state = MFCLOCK_STATE_RUNNING;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetProperties(MFCLOCK_PROPERTIES* props) override {
        if (!props) return E_POINTER;
        memset(props, 0, sizeof(*props));
        props->qwCorrelationRate = 10000000;
        props->dwClockFlags = MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ;
        props->qwClockFrequency = 10000000;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetUnderlyingClock(IMFClock** ppClock) override {
        if (!ppClock) return E_POINTER;
        *ppClock = static_cast<IMFClock*>(this);
        AddRef();
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CSystemTimeSource::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFClock) ||
        IsEqualGUID(riid, IID_IMFPresentationTimeSource)) {
        *ppv = static_cast<IMFPresentationTimeSource*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CSystemTimeSource::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CSystemTimeSource::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

class CPresentationClock : public IMFPresentationClock, public RefCounted {
    mutable std::mutex m_lock;
    MFCLOCK_STATE m_state = MFCLOCK_STATE_STOPPED;
    LONGLONG m_baseClockTime = 0;   // presentation time at last transition
    MFTIME m_baseSystemTime = 0;    // system time at last transition
    float m_rate = 1.0f;
    DWORD m_continuityKey = 0;
    ComPtr<IMFPresentationTimeSource> m_timeSource;
    std::vector<ComPtr<IMFClockStateSink>> m_sinks;

    LONGLONG TimeLocked() const {
        if (m_state != MFCLOCK_STATE_RUNNING) return m_baseClockTime;
        MFTIME now = SystemTime100ns();
        double elapsed = (double)(now - m_baseSystemTime) * (double)m_rate;
        return m_baseClockTime + (LONGLONG)elapsed;
    }
    std::vector<ComPtr<IMFClockStateSink>> SinksSnapshot() {
        std::lock_guard<std::mutex> lock_(m_lock);
        return m_sinks;
    }
public:
    CPresentationClock() : m_timeSource(new CSystemTimeSource()) {}
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetClockCharacteristics(DWORD* caps) override {
        if (!caps) return E_POINTER;
        *caps = MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCorrelatedTime(DWORD, LONGLONG* clockTime,
                                                MFTIME* systemTime) override {
        if (!clockTime || !systemTime) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *systemTime = SystemTime100ns();
        *clockTime = TimeLocked();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetContinuityKey(DWORD* key) override {
        if (!key) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *key = m_continuityKey;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetState(DWORD, MFCLOCK_STATE* state) override {
        if (!state) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *state = m_state;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetProperties(MFCLOCK_PROPERTIES* props) override {
        if (!props) return E_POINTER;
        memset(props, 0, sizeof(*props));
        props->qwCorrelationRate = 10000000;
        props->dwClockFlags = MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ;
        props->qwClockFrequency = 10000000;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTimeSource(IMFPresentationTimeSource* source) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_timeSource.Reset();
        if (source) { m_timeSource = ComPtr<IMFPresentationTimeSource>(source); m_timeSource->AddRef(); }
        else m_timeSource = ComPtr<IMFPresentationTimeSource>(new CSystemTimeSource());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTimeSource(IMFPresentationTimeSource** ppSource) override {
        if (!ppSource) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *ppSource = m_timeSource.Get();
        if (*ppSource) (*ppSource)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTime(MFTIME* phnsClockTime) override {
        if (!phnsClockTime) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *phnsClockTime = TimeLocked();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddClockStateSink(IMFClockStateSink* sink) override {
        if (!sink) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        for (auto& s : m_sinks) if (s.Get() == sink) return S_OK;
        ComPtr<IMFClockStateSink> held(sink); held->AddRef();
        m_sinks.push_back(held);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RemoveClockStateSink(IMFClockStateSink* sink) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_sinks.erase(std::remove_if(m_sinks.begin(), m_sinks.end(),
                                     [&](const ComPtr<IMFClockStateSink>& s) {
                                         return s.Get() == sink;
                                     }),
                      m_sinks.end());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Start(LONGLONG llClockStartOffset) override {
        bool restart = false;
        MFTIME now = SystemTime100ns();
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            restart = (m_state == MFCLOCK_STATE_PAUSED &&
                       llClockStartOffset == PRESENTATION_CURRENT_POSITION);
            if (llClockStartOffset != PRESENTATION_CURRENT_POSITION)
                m_baseClockTime = llClockStartOffset;
            else if (m_state == MFCLOCK_STATE_STOPPED)
                m_baseClockTime = 0;
            else
                m_baseClockTime = TimeLocked();
            m_baseSystemTime = now;
            m_state = MFCLOCK_STATE_RUNNING;
            m_continuityKey++;
        }
        for (auto& sink : SinksSnapshot()) {
            if (restart) sink->OnClockRestart(now);
            else sink->OnClockStart(now, llClockStartOffset);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        MFTIME now = SystemTime100ns();
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            m_baseClockTime = 0;
            m_baseSystemTime = now;
            m_state = MFCLOCK_STATE_STOPPED;
            m_continuityKey++;
        }
        for (auto& sink : SinksSnapshot()) sink->OnClockStop(now);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        MFTIME now = SystemTime100ns();
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            if (m_state != MFCLOCK_STATE_RUNNING)
                return MF_E_INVALID_STATE_TRANSITION;
            m_baseClockTime = TimeLocked();
            m_baseSystemTime = now;
            m_state = MFCLOCK_STATE_PAUSED;
        }
        for (auto& sink : SinksSnapshot()) sink->OnClockPause(now);
        return S_OK;
    }
    // Session rate control.
    HRESULT SetRate(float rate) {
        // Rate 0 freezes the clock in place (scrubbing); reverse playback
        // is session-level frame stepping, never a negative clock rate.
        if (rate < 0.0f) return MF_E_REVERSE_UNSUPPORTED;
        MFTIME now = SystemTime100ns();
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            m_baseClockTime = TimeLocked();
            m_baseSystemTime = now;
            m_rate = rate;
        }
        for (auto& sink : SinksSnapshot()) sink->OnClockSetRate(now, rate);
        return S_OK;
    }
    float Rate() {
        std::lock_guard<std::mutex> lock_(m_lock);
        return m_rate;
    }
};
HRESULT STDMETHODCALLTYPE CPresentationClock::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFClock) ||
        IsEqualGUID(riid, IID_IMFPresentationClock)) {
        *ppv = static_cast<IMFPresentationClock*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CPresentationClock::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CPresentationClock::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

// ============================================================================
// IMFCollection (topology node collections)
// ============================================================================
class CCollection : public IMFCollection, public RefCounted {
    std::vector<ComPtr<IUnknown>> m_items;
    std::mutex m_lock;
public:
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetElementCount(DWORD* count) override {
        if (!count) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *count = (DWORD)m_items.size();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetElement(DWORD index, IUnknown** ppElement) override {
        if (!ppElement) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (index >= m_items.size()) return E_INVALIDARG;
        *ppElement = m_items[index].Get();
        (*ppElement)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddElement(IUnknown* element) override {
        if (!element) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        ComPtr<IUnknown> held(element); held->AddRef();
        m_items.push_back(held);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RemoveElement(DWORD index, IUnknown** ppElement) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (index >= m_items.size()) return E_INVALIDARG;
        if (ppElement) {
            *ppElement = m_items[index].Get();
            (*ppElement)->AddRef();
        }
        m_items.erase(m_items.begin() + index);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE InsertElementAt(DWORD index, IUnknown* element) override {
        if (!element) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (index > m_items.size()) return E_INVALIDARG;
        ComPtr<IUnknown> held(element); held->AddRef();
        m_items.insert(m_items.begin() + index, held);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RemoveAllElements() override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_items.clear();
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CCollection::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFCollection)) {
        *ppv = static_cast<IMFCollection*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CCollection::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CCollection::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

// ============================================================================
// Topology node / topology
// ============================================================================
class CTopologyNode : public IMFTopologyNode, public RefCounted {
    AttrStore m_attrs;
    MF_TOPOLOGY_TYPE m_type;
    TOPOID m_id;
    ComPtr<IUnknown> m_object;
    // Outputs own the downstream node; inputs are weak (the topology owns
    // every node) to avoid a reference cycle.
    std::map<DWORD, std::pair<ComPtr<IMFTopologyNode>, DWORD>> m_outputs;
    std::map<DWORD, std::pair<IMFTopologyNode*, DWORD>> m_inputs;
    std::map<DWORD, ComPtr<IMFMediaType>> m_outputPrefTypes;
    std::map<DWORD, ComPtr<IMFMediaType>> m_inputPrefTypes;
    mutable std::mutex m_lock;
public:
    explicit CTopologyNode(MF_TOPOLOGY_TYPE type) : m_type(type) {
        static std::atomic<TOPOID> nextId{1};
        m_id = nextId++;
    }
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    MF_TOPOLOGY_TYPE NodeType() const { return m_type; }
    TOPOID Id() const { return m_id; }
    IUnknown* ObjectRaw() {
        std::lock_guard<std::mutex> lock_(m_lock);
        return m_object.Get();
    }
    void SetInputWeak(DWORD index, IMFTopologyNode* upstream, DWORD outputIndex) {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (upstream) m_inputs[index] = {upstream, outputIndex};
        else m_inputs.erase(index);
    }
    HRESULT STDMETHODCALLTYPE SetObject(IUnknown* object) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_object.Reset();
        if (object) { m_object = ComPtr<IUnknown>(object); m_object->AddRef(); }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetObject(IUnknown** ppObject) override {
        if (!ppObject) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *ppObject = m_object.Get();
        if (*ppObject) (*ppObject)->AddRef();
        return *ppObject ? S_OK : MF_E_NOT_FOUND;
    }
    HRESULT STDMETHODCALLTYPE GetNodeType(MF_TOPOLOGY_TYPE* type) override {
        if (!type) return E_POINTER;
        *type = m_type;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTopoNodeID(TOPOID* id) override {
        if (!id) return E_POINTER;
        *id = m_id;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTopoNodeID(TOPOID id) override {
        m_id = id;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputCount(DWORD* count) override {
        if (!count) return E_POINTER;
        switch (m_type) {
        case MF_TOPOLOGY_SOURCESTREAM_NODE: *count = 0; return S_OK;
        case MF_TOPOLOGY_OUTPUT_NODE: *count = 1; return S_OK;
        case MF_TOPOLOGY_TEE_NODE: *count = 1; return S_OK;
        default: break;
        }
        ComPtr<IMFTransform> transform;
        if (m_object && SUCCEEDED(m_object->QueryInterface(
                IID_IMFTransform, (void**)transform.ReleaseAndGetAddressOf()))) {
            DWORD inMin = 0, inMax = 0, outMin = 0, outMax = 0;
            if (SUCCEEDED(transform->GetStreamLimits(&inMin, &inMax, &outMin, &outMax))) {
                *count = inMax ? inMax : 1;
                return S_OK;
            }
        }
        *count = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputCount(DWORD* count) override {
        if (!count) return E_POINTER;
        switch (m_type) {
        case MF_TOPOLOGY_SOURCESTREAM_NODE: *count = 1; return S_OK;
        case MF_TOPOLOGY_OUTPUT_NODE: *count = 0; return S_OK;
        case MF_TOPOLOGY_TEE_NODE: {
            std::lock_guard<std::mutex> lock_(m_lock);
            *count = m_outputs.empty() ? 1 : (DWORD)m_outputs.rbegin()->first + 1;
            return S_OK;
        }
        default: break;
        }
        ComPtr<IMFTransform> transform;
        if (m_object && SUCCEEDED(m_object->QueryInterface(
                IID_IMFTransform, (void**)transform.ReleaseAndGetAddressOf()))) {
            DWORD inMin = 0, inMax = 0, outMin = 0, outMax = 0;
            if (SUCCEEDED(transform->GetStreamLimits(&inMin, &inMax, &outMin, &outMax))) {
                *count = outMax ? outMax : 1;
                return S_OK;
            }
        }
        *count = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ConnectOutput(DWORD outputIndex,
                                            IMFTopologyNode* downstream,
                                            DWORD inputIndex) override {
        if (!downstream) return E_POINTER;
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            ComPtr<IMFTopologyNode> held(downstream); held->AddRef();
            m_outputs[outputIndex] = {held, inputIndex};
        }
        if (auto* down = dynamic_cast<CTopologyNode*>(downstream))
            down->SetInputWeak(inputIndex, this, outputIndex);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DisconnectOutput(DWORD outputIndex) override {
        ComPtr<IMFTopologyNode> downstream;
        DWORD inputIndex = 0;
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            auto it = m_outputs.find(outputIndex);
            if (it == m_outputs.end()) return MF_E_NOT_FOUND;
            downstream = it->second.first;
            inputIndex = it->second.second;
            m_outputs.erase(it);
        }
        if (auto* down = dynamic_cast<CTopologyNode*>(downstream.Get()))
            down->SetInputWeak(inputIndex, nullptr, 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInput(DWORD inputIndex,
                                       IMFTopologyNode** ppUpstream,
                                       DWORD* pOutputIndex) override {
        if (!ppUpstream) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        auto it = m_inputs.find(inputIndex);
        if (it == m_inputs.end() || !it->second.first) return MF_E_NOT_FOUND;
        *ppUpstream = it->second.first;
        (*ppUpstream)->AddRef();
        if (pOutputIndex) *pOutputIndex = it->second.second;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutput(DWORD outputIndex,
                                        IMFTopologyNode** ppDownstream,
                                        DWORD* pInputIndex) override {
        if (!ppDownstream) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        auto it = m_outputs.find(outputIndex);
        if (it == m_outputs.end()) return MF_E_NOT_FOUND;
        *ppDownstream = it->second.first.Get();
        (*ppDownstream)->AddRef();
        if (pInputIndex) *pInputIndex = it->second.second;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOutputPrefType(DWORD index, IMFMediaType* type) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!type) { m_outputPrefTypes.erase(index); return S_OK; }
        ComPtr<IMFMediaType> held(type); held->AddRef();
        m_outputPrefTypes[index] = held;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputPrefType(DWORD index, IMFMediaType** ppType) override {
        if (!ppType) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        auto it = m_outputPrefTypes.find(index);
        if (it == m_outputPrefTypes.end()) return MF_E_NOT_FOUND;
        *ppType = it->second.Get();
        (*ppType)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetInputPrefType(DWORD index, IMFMediaType* type) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!type) { m_inputPrefTypes.erase(index); return S_OK; }
        ComPtr<IMFMediaType> held(type); held->AddRef();
        m_inputPrefTypes[index] = held;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputPrefType(DWORD index, IMFMediaType** ppType) override {
        if (!ppType) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        auto it = m_inputPrefTypes.find(index);
        if (it == m_inputPrefTypes.end()) return MF_E_NOT_FOUND;
        *ppType = it->second.Get();
        (*ppType)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CloneFrom(IMFTopologyNode* node) override {
        if (!node) return E_POINTER;
        MF_TOPOLOGY_TYPE type = MF_TOPOLOGY_MAX;
        node->GetNodeType(&type);
        if (type != m_type) return E_INVALIDARG;
        TOPOID id = 0;
        if (SUCCEEDED(node->GetTopoNodeID(&id))) m_id = id;
        ComPtr<IUnknown> object;
        if (SUCCEEDED(node->GetObject(object.ReleaseAndGetAddressOf())))
            SetObject(object.Get());
        node->CopyAllItems(static_cast<IMFAttributes*>(this));
        for (DWORD i = 0; i < 16; i++) {
            ComPtr<IMFMediaType> pref;
            if (SUCCEEDED(node->GetOutputPrefType(i, pref.ReleaseAndGetAddressOf())))
                SetOutputPrefType(i, pref.Get());
            pref.Reset();
            if (SUCCEEDED(node->GetInputPrefType(i, pref.ReleaseAndGetAddressOf())))
                SetInputPrefType(i, pref.Get());
        }
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CTopologyNode::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFTopologyNode)) {
        *ppv = static_cast<IMFTopologyNode*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CTopologyNode::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CTopologyNode::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CTopologyNode)

class CTopology : public IMFTopology, public RefCounted {
    AttrStore m_attrs;
    TOPOID m_id;
    std::vector<ComPtr<IMFTopologyNode>> m_nodes;
    mutable std::mutex m_lock;
public:
    CTopology() {
        static std::atomic<TOPOID> nextId{1};
        m_id = nextId++;
    }
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    std::vector<ComPtr<IMFTopologyNode>> NodesSnapshot() {
        std::lock_guard<std::mutex> lock_(m_lock);
        return m_nodes;
    }
    HRESULT STDMETHODCALLTYPE GetTopologyID(TOPOID* id) override {
        if (!id) return E_POINTER;
        *id = m_id;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddNode(IMFTopologyNode* node) override {
        if (!node) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        for (auto& n : m_nodes) if (n.Get() == node) return S_OK;
        ComPtr<IMFTopologyNode> held(node); held->AddRef();
        m_nodes.push_back(held);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RemoveNode(IMFTopologyNode* node) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        auto it = std::find_if(m_nodes.begin(), m_nodes.end(),
                               [&](const ComPtr<IMFTopologyNode>& n) {
                                   return n.Get() == node;
                               });
        if (it == m_nodes.end()) return MF_E_NOT_FOUND;
        m_nodes.erase(it);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNodeCount(WORD* count) override {
        if (!count) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *count = (WORD)m_nodes.size();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNode(WORD index, IMFTopologyNode** ppNode) override {
        if (!ppNode) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (index >= m_nodes.size()) return E_INVALIDARG;
        *ppNode = m_nodes[index].Get();
        (*ppNode)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clear() override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_nodes.clear();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CloneFrom(IMFTopology* topology) override {
        if (!topology) return E_POINTER;
        WORD count = 0;
        topology->GetNodeCount(&count);
        std::vector<ComPtr<IMFTopologyNode>> originals;
        std::vector<ComPtr<IMFTopologyNode>> clones;
        for (WORD i = 0; i < count; i++) {
            ComPtr<IMFTopologyNode> node;
            HRESULT hr = topology->GetNode(i, node.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
            MF_TOPOLOGY_TYPE type = MF_TOPOLOGY_MAX;
            node->GetNodeType(&type);
            ComPtr<CTopologyNode> clone(new CTopologyNode(type));
            hr = clone->CloneFrom(node.Get());
            if (FAILED(hr)) return hr;
            originals.push_back(node);
            ComPtr<IMFTopologyNode> cloneIface(clone.Get()); cloneIface->AddRef();
            clones.push_back(cloneIface);
        }
        // Reconnect by original-node identity.
        for (size_t i = 0; i < originals.size(); i++) {
            DWORD outputs = 0;
            originals[i]->GetOutputCount(&outputs);
            if (outputs == 0) outputs = 4; // tee with no object: probe
            for (DWORD o = 0; o < outputs; o++) {
                ComPtr<IMFTopologyNode> downstream;
                DWORD inputIndex = 0;
                if (FAILED(originals[i]->GetOutput(
                        o, downstream.ReleaseAndGetAddressOf(), &inputIndex)))
                    continue;
                for (size_t j = 0; j < originals.size(); j++) {
                    if (originals[j].Get() == downstream.Get()) {
                        clones[i]->ConnectOutput(o, clones[j].Get(), inputIndex);
                        break;
                    }
                }
            }
        }
        topology->CopyAllItems(static_cast<IMFAttributes*>(this));
        std::lock_guard<std::mutex> lock_(m_lock);
        m_nodes = clones;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNodeByID(TOPOID id, IMFTopologyNode** ppNode) override {
        if (!ppNode) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        for (auto& node : m_nodes) {
            TOPOID nodeId = 0;
            if (SUCCEEDED(node->GetTopoNodeID(&nodeId)) && nodeId == id) {
                *ppNode = node.Get();
                (*ppNode)->AddRef();
                return S_OK;
            }
        }
        return MF_E_NOT_FOUND;
    }
    HRESULT NodeCollection(MF_TOPOLOGY_TYPE type, IMFCollection** ppCollection) {
        if (!ppCollection) return E_POINTER;
        ComPtr<CCollection> collection(new CCollection());
        std::lock_guard<std::mutex> lock_(m_lock);
        for (auto& node : m_nodes) {
            MF_TOPOLOGY_TYPE nodeType = MF_TOPOLOGY_MAX;
            node->GetNodeType(&nodeType);
            if (nodeType == type) collection->AddElement(node.Get());
        }
        *ppCollection = collection.Detach();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSourceNodeCollection(IMFCollection** ppCollection) override {
        return NodeCollection(MF_TOPOLOGY_SOURCESTREAM_NODE, ppCollection);
    }
    HRESULT STDMETHODCALLTYPE GetOutputNodeCollection(IMFCollection** ppCollection) override {
        return NodeCollection(MF_TOPOLOGY_OUTPUT_NODE, ppCollection);
    }
};
HRESULT STDMETHODCALLTYPE CTopology::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFTopology)) {
        *ppv = static_cast<IMFTopology*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CTopology::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CTopology::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CTopology)

} // namespace

namespace {

// ============================================================================
// Internal FFmpeg decoder MFT (topology-completion fallback)
// ============================================================================
class CInternalDecoderMft : public IMFTransform, public RefCounted {
    bool m_video;
    ComPtr<IMFMediaType> m_inputType;
    ComPtr<IMFMediaType> m_outputType;
    AVCodecContext* m_dec = nullptr;
    SwsContext* m_sws = nullptr;
    SwrContext* m_swr = nullptr;
    std::deque<ComPtr<IMFSample>> m_outputQueue;
    bool m_draining = false;
    std::mutex m_lock;

    void CloseDecoderLocked() {
        if (m_sws) { sws_freeContext(m_sws); m_sws = nullptr; }
        if (m_swr) { swr_free(&m_swr); }
        if (m_dec) avcodec_free_context(&m_dec);
        m_outputQueue.clear();
        m_draining = false;
    }
    HRESULT OpenDecoderLocked() {
        if (m_dec) return S_OK;
        if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
        GUID subtype = GUID_NULL;
        m_inputType->GetGUID(MF_MT_SUBTYPE, &subtype);
        bool isVideo = false;
        AVCodecID codecId = CodecIdForSubtype(subtype, &isVideo);
        if (codecId == AV_CODEC_ID_NONE || isVideo != m_video)
            return MF_E_INVALIDMEDIATYPE;
        const AVCodec* codec = avcodec_find_decoder(codecId);
        if (!codec) return MF_E_INVALIDMEDIATYPE;
        m_dec = avcodec_alloc_context3(codec);
        if (!m_dec) return E_OUTOFMEMORY;
        m_dec->pkt_timebase = AVRational{1, 10000000};
        UINT64 frameSize = 0;
        if (SUCCEEDED(m_inputType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize))) {
            m_dec->width = (int)(frameSize >> 32);
            m_dec->height = (int)(frameSize & 0xFFFFFFFF);
        }
        UINT32 v = 0;
        if (SUCCEEDED(m_inputType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)))
            m_dec->sample_rate = (int)v;
        if (SUCCEEDED(m_inputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
            av_channel_layout_default(&m_dec->ch_layout, (int)v);
        // Extradata: sequence header first, then user data (AAC ASC etc.).
        for (REFGUID key : {MF_MT_MPEG_SEQUENCE_HEADER, MF_MT_USER_DATA}) {
            UINT32 extraSize = 0;
            if (SUCCEEDED(m_inputType->GetBlobSize(key, &extraSize)) &&
                extraSize > 0 && extraSize < 1024 * 1024) {
                m_dec->extradata =
                    (uint8_t*)av_mallocz(extraSize + AV_INPUT_BUFFER_PADDING_SIZE);
                if (m_dec->extradata) {
                    if (SUCCEEDED(m_inputType->GetBlob(
                            key, m_dec->extradata, extraSize, &extraSize)))
                        m_dec->extradata_size = (int)extraSize;
                    else
                        av_freep(&m_dec->extradata);
                }
                if (m_dec->extradata_size > 0) break;
            }
        }
        m_dec->thread_count = 0;
        if (avcodec_open2(m_dec, codec, nullptr) < 0) {
            CloseDecoderLocked();
            return MF_E_INVALIDMEDIATYPE;
        }
        return S_OK;
    }
    HRESULT MakeOutputSampleLocked(AVFrame* frame, IMFSample** ppSample) {
        *ppSample = nullptr;
        GUID outSubtype = GUID_NULL;
        if (m_outputType) m_outputType->GetGUID(MF_MT_SUBTYPE, &outSubtype);
        ComPtr<IMFSample> sample;
        HRESULT hr = CreateSample(sample.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        int64_t pts = frame->best_effort_timestamp;
        sample->SetSampleTime(pts == AV_NOPTS_VALUE ? 0 : pts);
        if (m_video) {
            int outW = frame->width, outH = frame->height;
            UINT64 frameSize = 0;
            if (m_outputType &&
                SUCCEEDED(m_outputType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)) &&
                (frameSize >> 32) > 0 && (frameSize & 0xFFFFFFFF) > 0) {
                outW = (int)(frameSize >> 32);
                outH = (int)(frameSize & 0xFFFFFFFF);
            }
            bool rgb32 = IsEqualGUID(outSubtype, MFVideoFormat_RGB32) != FALSE;
            AVPixelFormat outFmt = rgb32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
            DWORD size = rgb32 ? (DWORD)outW * outH * 4
                               : (DWORD)outW * outH * 3 / 2;
            ComPtr<IMFMediaBuffer> buffer;
            hr = CreateMemoryBuffer(size, 0, buffer.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
            BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
            buffer->Lock(&dest, &maxLen, &curLen);
            uint8_t* planes[4] = {dest, dest + (size_t)outW * outH, nullptr, nullptr};
            int strides[4] = {rgb32 ? outW * 4 : outW, outW, 0, 0};
            m_sws = sws_getCachedContext(m_sws, frame->width, frame->height,
                                         (AVPixelFormat)frame->format, outW, outH,
                                         outFmt, SWS_BILINEAR, nullptr, nullptr,
                                         nullptr);
            if (!m_sws) { buffer->Unlock(); return E_OUTOFMEMORY; }
            sws_scale(m_sws, frame->data, frame->linesize, 0, frame->height,
                      planes, strides);
            buffer->Unlock();
            buffer->SetCurrentLength(size);
            sample->AddBuffer(buffer.Get());
            if (frame->duration > 0) sample->SetSampleDuration(frame->duration);
        } else {
            bool floatOut = IsEqualGUID(outSubtype, MFAudioFormat_Float) != FALSE;
            int outRate = frame->sample_rate;
            int outChannels = frame->ch_layout.nb_channels;
            UINT32 v = 0;
            if (m_outputType &&
                SUCCEEDED(m_outputType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v > 0)
                outRate = (int)v;
            if (m_outputType &&
                SUCCEEDED(m_outputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
                outChannels = (int)v;
            AVChannelLayout outLayout{};
            av_channel_layout_default(&outLayout, outChannels);
            AVSampleFormat outFmt = floatOut ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16;
            if (!m_swr) {
                if (swr_alloc_set_opts2(&m_swr, &outLayout, outFmt, outRate,
                                        &frame->ch_layout,
                                        (AVSampleFormat)frame->format,
                                        frame->sample_rate, 0, nullptr) < 0 ||
                    swr_init(m_swr) < 0) {
                    av_channel_layout_uninit(&outLayout);
                    return E_OUTOFMEMORY;
                }
            }
            av_channel_layout_uninit(&outLayout);
            int64_t outSamples = swr_get_out_samples(m_swr, frame->nb_samples);
            if (outSamples < 0) outSamples = frame->nb_samples;
            int bytesPerSample = floatOut ? 4 : 2;
            DWORD size = (DWORD)(outSamples * outChannels * bytesPerSample);
            ComPtr<IMFMediaBuffer> buffer;
            hr = CreateMemoryBuffer(size ? size : 1, 0, buffer.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
            BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
            buffer->Lock(&dest, &maxLen, &curLen);
            uint8_t* outPlanes[1] = {dest};
            int converted = swr_convert(m_swr, outPlanes, (int)outSamples,
                                        (const uint8_t**)frame->data,
                                        frame->nb_samples);
            buffer->Unlock();
            if (converted < 0) return MF_E_INVALIDREQUEST;
            buffer->SetCurrentLength(
                (DWORD)(converted * outChannels * bytesPerSample));
            sample->AddBuffer(buffer.Get());
            if (outRate > 0)
                sample->SetSampleDuration((LONGLONG)converted * 10000000 / outRate);
        }
        *ppSample = sample.Detach();
        return S_OK;
    }
    HRESULT ReceiveFramesLocked() {
        for (;;) {
            AVFrame* frame = av_frame_alloc();
            if (!frame) return E_OUTOFMEMORY;
            int r = avcodec_receive_frame(m_dec, frame);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) {
                av_frame_free(&frame);
                return S_OK;
            }
            if (r < 0) { av_frame_free(&frame); return MF_E_INVALIDREQUEST; }
            ComPtr<IMFSample> sample;
            HRESULT hr = MakeOutputSampleLocked(frame, sample.ReleaseAndGetAddressOf());
            av_frame_free(&frame);
            if (FAILED(hr)) return hr;
            m_outputQueue.push_back(sample);
        }
    }
public:
    explicit CInternalDecoderMft(bool video) : m_video(video) {}
    ~CInternalDecoderMft() { CloseDecoderLocked(); }
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetStreamLimits(DWORD* a, DWORD* b, DWORD* c, DWORD* d) override {
        if (a) *a = 1; if (b) *b = 1; if (c) *c = 1; if (d) *d = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamCount(DWORD* a, DWORD* b) override {
        if (a) *a = 1; if (b) *b = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*) override {
        return E_NOTIMPL; // IDs are 0..n-1
    }
    HRESULT STDMETHODCALLTYPE GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO* info) override {
        if (!info) return E_POINTER;
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        memset(info, 0, sizeof(*info));
        info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES |
                        MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO* info) override {
        if (!info) return E_POINTER;
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        memset(info, 0, sizeof(*info));
        info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES |
                        MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
        UINT64 frameSize = 0;
        if (m_video && m_outputType &&
            SUCCEEDED(m_outputType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)))
            info->cbSize = (DWORD)(frameSize >> 32) * (DWORD)(frameSize & 0xFFFFFFFF) * 3 / 2;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAttributes(IMFAttributes** attributes) override {
        if (!attributes) return E_POINTER;
        HRESULT hr = CreateAttributes(attributes);
        if (SUCCEEDED(hr)) (*attributes)->SetUINT32(MF_TRANSFORM_ASYNC, 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetInputStreamAttributes(DWORD, IMFAttributes** attributes) override {
        if (attributes) *attributes = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStreamAttributes(DWORD, IMFAttributes** attributes) override {
        if (attributes) *attributes = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE DeleteInputStream(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AddInputStreams(DWORD, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputAvailableType(DWORD id, DWORD index,
                                                    IMFMediaType** type) override {
        if (!type) return E_POINTER;
        *type = nullptr;
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (index != 0 || !m_inputType) return MF_E_NO_MORE_TYPES;
        return CloneMediaType(m_inputType.Get(), type);
    }
    HRESULT STDMETHODCALLTYPE GetOutputAvailableType(DWORD id, DWORD index,
                                                     IMFMediaType** type) override {
        if (!type) return E_POINTER;
        *type = nullptr;
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (index > 1) return MF_E_NO_MORE_TYPES;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
        ComPtr<IMFMediaType> out;
        HRESULT hr = CloneMediaType(m_inputType.Get(), out.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        out->SetGUID(MF_MT_SUBTYPE,
                     m_video ? (index == 0 ? MFVideoFormat_NV12 : MFVideoFormat_RGB32)
                             : (index == 0 ? MFAudioFormat_PCM : MFAudioFormat_Float));
        out->SetUINT32(MF_MT_COMPRESSED, 0);
        if (!m_video) {
            out->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, index == 0 ? 16 : 32);
            UINT32 rate = 0, channels = 0;
            m_inputType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
            m_inputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
            if (rate && channels)
                out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                               rate * channels * (index == 0 ? 2 : 4));
            out->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,
                           (channels ? channels : 2) * (index == 0 ? 2 : 4));
        }
        *type = out.Detach();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetInputType(DWORD id, IMFMediaType* type, DWORD) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        std::lock_guard<std::mutex> lock_(m_lock);
        CloseDecoderLocked();
        m_inputType.Reset();
        if (!type) return S_OK;
        GUID major = GUID_NULL, subtype = GUID_NULL;
        if (!TypeMajorSubtype(type, major, subtype)) return MF_E_INVALIDMEDIATYPE;
        bool isVideo = false;
        if (CodecIdForSubtype(subtype, &isVideo) == AV_CODEC_ID_NONE ||
            isVideo != m_video)
            return MF_E_INVALIDMEDIATYPE;
        return CloneMediaType(type, m_inputType.ReleaseAndGetAddressOf());
    }
    HRESULT STDMETHODCALLTYPE SetOutputType(DWORD id, IMFMediaType* type, DWORD) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        std::lock_guard<std::mutex> lock_(m_lock);
        m_outputType.Reset();
        if (m_swr) { swr_free(&m_swr); }
        if (!type) return S_OK;
        GUID major = GUID_NULL, subtype = GUID_NULL;
        if (!TypeMajorSubtype(type, major, subtype)) return MF_E_INVALIDMEDIATYPE;
        bool ok = m_video
            ? (IsEqualGUID(subtype, MFVideoFormat_NV12) ||
               IsEqualGUID(subtype, MFVideoFormat_RGB32))
            : (IsEqualGUID(subtype, MFAudioFormat_PCM) ||
               IsEqualGUID(subtype, MFAudioFormat_Float));
        if (!ok) return MF_E_INVALIDMEDIATYPE;
        return CloneMediaType(type, m_outputType.ReleaseAndGetAddressOf());
    }
    HRESULT STDMETHODCALLTYPE GetInputCurrentType(DWORD id, IMFMediaType** type) override {
        if (!type) return E_POINTER;
        *type = nullptr;
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
        return CloneMediaType(m_inputType.Get(), type);
    }
    HRESULT STDMETHODCALLTYPE GetOutputCurrentType(DWORD id, IMFMediaType** type) override {
        if (!type) return E_POINTER;
        *type = nullptr;
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (!m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
        return CloneMediaType(m_outputType.Get(), type);
    }
    HRESULT STDMETHODCALLTYPE GetInputStatus(DWORD id, DWORD* flags) override {
        if (!flags) return E_POINTER;
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        *flags = MFT_INPUT_STATUS_ACCEPT_DATA;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStatus(DWORD* flags) override {
        if (!flags) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        *flags = m_outputQueue.empty() ? 0 : MFT_OUTPUT_STATUS_SAMPLE_READY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOutputBounds(LONGLONG, LONGLONG) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ProcessEvent(DWORD, IMFMediaEvent*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        switch (message) {
        case MFT_MESSAGE_COMMAND_FLUSH:
            m_outputQueue.clear();
            m_draining = false;
            if (m_dec) avcodec_flush_buffers(m_dec);
            return S_OK;
        case MFT_MESSAGE_COMMAND_DRAIN: {
            HRESULT hr = OpenDecoderLocked();
            if (FAILED(hr)) return hr;
            m_draining = true;
            avcodec_send_packet(m_dec, nullptr);
            return ReceiveFramesLocked();
        }
        case MFT_MESSAGE_SET_D3D_MANAGER:
            return E_NOTIMPL;
        default:
            return S_OK; // begin/end streaming, start/end of stream, ...
        }
    }
    HRESULT STDMETHODCALLTYPE ProcessInput(DWORD id, IMFSample* sample, DWORD) override {
        if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (!sample) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        HRESULT hr = OpenDecoderLocked();
        if (FAILED(hr)) return hr;
        DWORD total = 0;
        sample->GetTotalLength(&total);
        AVPacket* pkt = av_packet_alloc();
        if (!pkt) return E_OUTOFMEMORY;
        if (total > 0 && av_new_packet(pkt, (int)total) < 0) {
            av_packet_free(&pkt);
            return E_OUTOFMEMORY;
        }
        if (total > 0) {
            ComPtr<IMFMediaBuffer> buffer;
            hr = sample->ConvertToContiguousBuffer(buffer.ReleaseAndGetAddressOf());
            if (SUCCEEDED(hr)) {
                BYTE* src = nullptr; DWORD maxLen = 0, curLen = 0;
                if (SUCCEEDED(buffer->Lock(&src, &maxLen, &curLen))) {
                    memcpy(pkt->data, src, std::min<DWORD>(curLen, total));
                    buffer->Unlock();
                }
            }
        }
        LONGLONG time = 0, duration = 0;
        if (SUCCEEDED(sample->GetSampleTime(&time))) pkt->pts = pkt->dts = time;
        if (SUCCEEDED(sample->GetSampleDuration(&duration))) pkt->duration = duration;
        UINT32 clean = 0;
        if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean)
            pkt->flags |= AV_PKT_FLAG_KEY;
        int r = avcodec_send_packet(m_dec, pkt);
        if (r == AVERROR(EAGAIN)) {
            hr = ReceiveFramesLocked();
            if (SUCCEEDED(hr)) r = avcodec_send_packet(m_dec, pkt);
        }
        av_packet_free(&pkt);
        if (r < 0 && r != AVERROR(EAGAIN)) return MF_E_INVALIDREQUEST;
        return ReceiveFramesLocked();
    }
    HRESULT STDMETHODCALLTYPE ProcessOutput(DWORD, DWORD count,
                                            MFT_OUTPUT_DATA_BUFFER* samples,
                                            DWORD* status) override {
        if (!samples || count == 0) return E_POINTER;
        if (status) *status = 0;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_outputQueue.empty()) return MF_E_TRANSFORM_NEED_MORE_INPUT;
        ComPtr<IMFSample> sample = m_outputQueue.front();
        m_outputQueue.pop_front();
        if (samples[0].pSample) {
            // Caller allocated: copy buffers + timestamps into it.
            IMFSample* dest = samples[0].pSample;
            dest->RemoveAllBuffers();
            DWORD buffers = 0;
            sample->GetBufferCount(&buffers);
            for (DWORD i = 0; i < buffers; i++) {
                ComPtr<IMFMediaBuffer> buffer;
                if (SUCCEEDED(sample->GetBufferByIndex(
                        i, buffer.ReleaseAndGetAddressOf())))
                    dest->AddBuffer(buffer.Get());
            }
            LONGLONG time = 0, duration = 0;
            if (SUCCEEDED(sample->GetSampleTime(&time))) dest->SetSampleTime(time);
            if (SUCCEEDED(sample->GetSampleDuration(&duration)))
                dest->SetSampleDuration(duration);
        } else {
            samples[0].pSample = sample.Detach();
        }
        samples[0].dwStatus = 0;
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CInternalDecoderMft::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFTransform)) {
        *ppv = static_cast<IMFTransform*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CInternalDecoderMft::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CInternalDecoderMft::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

// ============================================================================
// Type negotiation + topology resolution
// ============================================================================
// Desired raw output type for a renderer branch, derived from the native
// (compressed or raw) source type.
HRESULT BuildRawType(IMFMediaType* nativeType, bool video, IMFMediaType** ppType) {
    ComPtr<IMFMediaType> type;
    HRESULT hr = CloneMediaType(nativeType, type.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    type->SetGUID(MF_MT_MAJOR_TYPE, video ? MFMediaType_Video : MFMediaType_Audio);
    type->SetGUID(MF_MT_SUBTYPE, video ? MFVideoFormat_NV12 : MFAudioFormat_PCM);
    type->SetUINT32(MF_MT_COMPRESSED, 0);
    type->DeleteItem(MF_MT_MPEG_SEQUENCE_HEADER);
    type->DeleteItem(MF_MT_USER_DATA);
    if (!video) {
        UINT32 rate = 0, channels = 0;
        type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        if (!rate) { rate = 48000; type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate); }
        if (!channels) { channels = 2; type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels); }
        type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels * 2);
        type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, rate * channels * 2);
    }
    *ppType = type.Detach();
    return S_OK;
}

bool IsRendererRawSubtype(REFGUID subtype, bool video) {
    if (video)
        return IsEqualGUID(subtype, MFVideoFormat_NV12) ||
               IsEqualGUID(subtype, MFVideoFormat_RGB32) ||
               IsEqualGUID(subtype, MFVideoFormat_YV12) ||
               IsEqualGUID(subtype, MFVideoFormat_I420) ||
               IsEqualGUID(subtype, MFVideoFormat_YUY2) ||
               IsEqualGUID(subtype, MFVideoFormat_UYVY);
    return IsEqualGUID(subtype, MFAudioFormat_PCM) ||
           IsEqualGUID(subtype, MFAudioFormat_Float);
}

// StarPlayer generic decoder CLSIDs (src/StarPlayerGUIDs.h C807/C808).
const CLSID kStarVideoDecoderClsid =
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x07}};
const CLSID kStarAudioDecoderClsid =
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x08}};

// Create a decoder for `nativeType`: StarPlayer's generic decoder MFT from
// StarPlayerShellExt.dll when present and accepting the type, otherwise the
// internal FFmpeg decoder. Input/output types are set on success.
HRESULT CreateDecoderForType(IMFMediaType* nativeType, bool video,
                             IMFMediaType* desiredOutput,
                             IMFTransform** ppTransform,
                             IMFMediaType** ppOutputType) {
    *ppTransform = nullptr;
    *ppOutputType = nullptr;
    auto tryDecoder = [&](IMFTransform* transform) -> HRESULT {
        HRESULT hr = transform->SetInputType(0, nativeType, 0);
        if (FAILED(hr)) return hr;
        // Preferred output first, then whatever raw types it offers.
        if (desiredOutput &&
            SUCCEEDED(transform->SetOutputType(0, desiredOutput, 0))) {
            *ppOutputType = desiredOutput;
            desiredOutput->AddRef();
            return S_OK;
        }
        for (DWORD i = 0; i < 16; i++) {
            ComPtr<IMFMediaType> candidate;
            if (FAILED(transform->GetOutputAvailableType(
                    0, i, candidate.ReleaseAndGetAddressOf())))
                break;
            GUID major = GUID_NULL, subtype = GUID_NULL;
            if (!TypeMajorSubtype(candidate.Get(), major, subtype)) continue;
            if (!IsRendererRawSubtype(subtype, video)) continue;
            // Fill in dimensions/rate from the desired type when missing.
            if (desiredOutput) {
                UINT64 frameSize = 0;
                if (SUCCEEDED(desiredOutput->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)) &&
                    frameSize)
                    candidate->SetUINT64(MF_MT_FRAME_SIZE, frameSize);
                UINT32 v = 0;
                if (SUCCEEDED(desiredOutput->GetUINT32(
                        MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v)
                    candidate->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, v);
                if (SUCCEEDED(desiredOutput->GetUINT32(
                        MF_MT_AUDIO_NUM_CHANNELS, &v)) && v)
                    candidate->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, v);
            }
            if (SUCCEEDED(transform->SetOutputType(0, candidate.Get(), 0))) {
                *ppOutputType = candidate.Detach();
                return S_OK;
            }
        }
        return MF_E_INVALIDMEDIATYPE;
    };

    ComPtr<IMFTransform> star;
    if (SUCCEEDED(CreateViaShellExt(video ? kStarVideoDecoderClsid
                                          : kStarAudioDecoderClsid,
                                    IID_IMFTransform,
                                    (void**)star.ReleaseAndGetAddressOf())) &&
        star) {
        if (SUCCEEDED(tryDecoder(star.Get()))) {
            *ppTransform = star.Detach();
            return S_OK;
        }
    }
    ComPtr<CInternalDecoderMft> internal(new CInternalDecoderMft(video));
    HRESULT hr = tryDecoder(internal.Get());
    if (FAILED(hr)) return hr;
    *ppTransform = internal.Detach();
    return S_OK;
}

// Negotiate one transform in a user-supplied chain.
HRESULT NegotiateTransform(IMFTransform* transform, IMFMediaType* inputType,
                           IMFMediaType* desiredOutput, bool video,
                           IMFMediaType** ppOutputType) {
    *ppOutputType = nullptr;
    ComPtr<IMFMediaType> currentIn;
    if (FAILED(transform->GetInputCurrentType(0, currentIn.ReleaseAndGetAddressOf()))) {
        HRESULT hr = transform->SetInputType(0, inputType, 0);
        if (FAILED(hr)) return hr;
    }
    ComPtr<IMFMediaType> currentOut;
    if (SUCCEEDED(transform->GetOutputCurrentType(0, currentOut.ReleaseAndGetAddressOf())) &&
        currentOut) {
        *ppOutputType = currentOut.Detach();
        return S_OK;
    }
    if (desiredOutput &&
        SUCCEEDED(transform->SetOutputType(0, desiredOutput, 0))) {
        *ppOutputType = desiredOutput;
        desiredOutput->AddRef();
        return S_OK;
    }
    for (DWORD i = 0; i < 16; i++) {
        ComPtr<IMFMediaType> candidate;
        if (FAILED(transform->GetOutputAvailableType(
                0, i, candidate.ReleaseAndGetAddressOf())))
            break;
        GUID major = GUID_NULL, subtype = GUID_NULL;
        if (!TypeMajorSubtype(candidate.Get(), major, subtype)) continue;
        if (desiredOutput) {
            UINT64 frameSize = 0;
            if (SUCCEEDED(desiredOutput->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)) &&
                frameSize)
                candidate->SetUINT64(MF_MT_FRAME_SIZE, frameSize);
        }
        (void)video;
        if (SUCCEEDED(transform->SetOutputType(0, candidate.Get(), 0))) {
            *ppOutputType = candidate.Detach();
            return S_OK;
        }
    }
    return MF_E_INVALIDMEDIATYPE;
}


// One downstream chain segment: zero or more transforms, then either a
// leaf stream sink or tee children (fan-out). A pipeline root chain with
// children is a tee (possibly with a shared decoder in `transforms`
// inserted by partial-topology completion before the fan-out).
struct Chain {
    std::vector<ComPtr<IMFTransform>> transforms;
    ComPtr<IMFMediaSink> sink;           // leaf only
    ComPtr<IMFStreamSink> streamSink;    // leaf only
    std::vector<std::shared_ptr<Chain>> children; // tee fan-out
    ComPtr<IMFTopologyNode> headNode;    // first node of this segment
    ComPtr<IMFTopologyNode> upstreamNode; // node feeding headNode
    DWORD upstreamOutput = 0;
    bool isTee = false;
    UINT64 branchDropped = 0; // tee branch delivery failures (isolated)
    UINT64 thinCounter = 0;   // thinning counter (renderer leaves)
    bool IsLeaf() const { return streamSink.Get() != nullptr; }
};

struct Pipeline {
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFPresentationDescriptor> presentation;
    ComPtr<IMFStreamDescriptor> streamDescriptor;
    DWORD streamId = 0;
    bool video = false;
    ComPtr<IMFMediaType> nativeType;
    ComPtr<IMFMediaType> finalType;
    std::shared_ptr<Chain> root;
    ComPtr<IMFMediaStream> stream; // filled when the source starts
    bool requested = false;
    bool eos = false;
    LONGLONG timeOffset = 0;  // sequencer segment offset (presentation)
    bool outputRaw = false;   // decoded/raw samples reach the leaves
    LONGLONG mediaStart = 0;  // MF_TOPONODE_MEDIASTART (segment-local)
};

void ForEachChain(const std::shared_ptr<Chain>& chain,
                  const std::function<void(Chain&)>& fn) {
    if (!chain) return;
    fn(*chain);
    for (auto& child : chain->children) ForEachChain(child, fn);
}
std::vector<ComPtr<IMFMediaSink>> CollectSinks(
    const std::vector<std::shared_ptr<Pipeline>>& pipelines) {
    std::vector<ComPtr<IMFMediaSink>> sinks;
    for (auto& pipeline : pipelines)
        ForEachChain(pipeline->root, [&](Chain& chain) {
            if (chain.sink &&
                std::find_if(sinks.begin(), sinks.end(),
                             [&](const ComPtr<IMFMediaSink>& s) {
                                 return s.Get() == chain.sink.Get();
                             }) == sinks.end())
                sinks.push_back(chain.sink);
        });
    return sinks;
}
bool IsRendererSink(IMFMediaSink* sink) {
    if (!sink) return false;
    ComPtr<IUnknown> stats;
    if (SUCCEEDED(sink->QueryInterface(
            IID_IStarShimRendererStats,
            (void**)stats.ReleaseAndGetAddressOf())))
        return true;
    // IMFVideoRenderer IID (evr.h), by value like mf_evr.cpp.
    static const IID kIidVideoRenderer =
        {0xdfdfd197, 0xa9ca, 0x43d8, {0xb3, 0x41, 0x6a, 0xf3, 0x50, 0x37, 0x92, 0xcd}};
    ComPtr<IUnknown> renderer;
    return SUCCEEDED(sink->QueryInterface(
        kIidVideoRenderer, (void**)renderer.ReleaseAndGetAddressOf()));
}

// Activate an output/transform node object (IMFActivate or the object
// itself) to the requested interface.
template <typename T>
HRESULT ActivateNodeObject(IMFTopologyNode* node, REFIID riid, ComPtr<T>& out) {
    out.Reset();
    ComPtr<IUnknown> object;
    HRESULT hr = node->GetObject(object.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !object) return MF_E_INVALIDREQUEST;
    if (SUCCEEDED(object->QueryInterface(riid, (void**)out.ReleaseAndGetAddressOf())) &&
        out)
        return S_OK;
    ComPtr<IMFActivate> activate;
    if (FAILED(object->QueryInterface(IID_IMFActivate,
                                      (void**)activate.ReleaseAndGetAddressOf())))
        return MF_E_INVALIDREQUEST;
    hr = activate->ActivateObject(riid, (void**)out.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    // Record the activated object on the node, like the real topology
    // loader, so GetFullTopology exposes the sink/transform.
    node->SetObject(out.Get());
    return S_OK;
}

// Build the chain segment starting at `node` (transform / tee / output),
// following connections downstream. `upstream`/`upstreamOutput` identify
// the connection feeding `node` (for decoder insertion rewiring).
HRESULT BuildChain(IMFTopologyNode* node, IMFTopologyNode* upstream,
                   DWORD upstreamOutput, int depth,
                   std::shared_ptr<Chain>& outChain) {
    if (!node || depth > 32) return MF_E_INVALIDREQUEST;
    auto chain = std::make_shared<Chain>();
    chain->headNode = ComPtr<IMFTopologyNode>(node);
    chain->headNode->AddRef();
    if (upstream) {
        chain->upstreamNode = ComPtr<IMFTopologyNode>(upstream);
        chain->upstreamNode->AddRef();
    }
    chain->upstreamOutput = upstreamOutput;
    ComPtr<IMFTopologyNode> cursor(node);
    cursor->AddRef();
    for (;;) {
        MF_TOPOLOGY_TYPE type = MF_TOPOLOGY_MAX;
        cursor->GetNodeType(&type);
        if (type == MF_TOPOLOGY_OUTPUT_NODE) {
            if (!chain->transforms.empty() || !chain->children.empty())
                return MF_E_INVALIDREQUEST;
            HRESULT hr = ActivateNodeObject<IMFMediaSink>(
                cursor.Get(), IID_IMFMediaSink, chain->sink);
            if (SUCCEEDED(hr) && chain->sink) {
                DWORD sinkCount = 0;
                chain->sink->GetStreamSinkCount(&sinkCount);
                if (sinkCount > 0)
                    chain->sink->GetStreamSinkByIndex(
                        0, chain->streamSink.ReleaseAndGetAddressOf());
                if (!chain->streamSink)
                    chain->sink->AddStreamSink(
                        0, nullptr, chain->streamSink.ReleaseAndGetAddressOf());
            } else {
                hr = ActivateNodeObject<IMFStreamSink>(
                    cursor.Get(), IID_IMFStreamSink, chain->streamSink);
                if (SUCCEEDED(hr) && chain->streamSink)
                    chain->streamSink->GetMediaSink(
                        chain->sink.ReleaseAndGetAddressOf());
            }
            if (!chain->streamSink) return MF_E_INVALIDREQUEST;
            outChain = chain;
            return S_OK;
        }
        if (type == MF_TOPOLOGY_TEE_NODE) {
            if (!chain->transforms.empty()) {
                // Transforms before a tee live in the parent chain; this
                // segment is the tee itself (handled by the caller path
                // below via children), so this state is unreachable.
                return MF_E_INVALIDREQUEST;
            }
            chain->isTee = true;
            for (DWORD i = 0; i < 16; i++) {
                ComPtr<IMFTopologyNode> downstream;
                DWORD inputIndex = 0;
                if (FAILED(cursor->GetOutput(
                        i, downstream.ReleaseAndGetAddressOf(), &inputIndex)))
                    continue;
                std::shared_ptr<Chain> child;
                HRESULT hr = BuildChain(downstream.Get(), cursor.Get(), i,
                                        depth + 1, child);
                if (FAILED(hr)) return hr;
                chain->children.push_back(child);
            }
            if (chain->children.empty()) return MF_E_INVALIDREQUEST;
            outChain = chain;
            return S_OK;
        }
        if (type == MF_TOPOLOGY_TRANSFORM_NODE) {
            ComPtr<IMFTransform> transform;
            HRESULT hr = ActivateNodeObject<IMFTransform>(
                cursor.Get(), IID_IMFTransform, transform);
            if (FAILED(hr)) return hr;
            chain->transforms.push_back(transform);
            ComPtr<IMFTopologyNode> downstream;
            DWORD inputIndex = 0;
            hr = cursor->GetOutput(0, downstream.ReleaseAndGetAddressOf(),
                                   &inputIndex);
            if (FAILED(hr) || !downstream) return MF_E_INVALIDREQUEST;
            MF_TOPOLOGY_TYPE downType = MF_TOPOLOGY_MAX;
            downstream->GetNodeType(&downType);
            if (downType == MF_TOPOLOGY_TRANSFORM_NODE) {
                cursor = downstream; // merge consecutive transforms
                continue;
            }
            // Tee or output downstream of the transform(s): child segment.
            std::shared_ptr<Chain> child;
            hr = BuildChain(downstream.Get(), cursor.Get(), 0, depth + 1,
                            child);
            if (FAILED(hr)) return hr;
            chain->children.push_back(child);
            outChain = chain;
            return S_OK;
        }
        return MF_E_INVALIDREQUEST; // source node downstream, etc.
    }
}

// Insert a decoder MFT into `chain` (which must have no transforms yet),
// rewiring upstream -> decoder -> chain head in the full topology. This
// is partial-topology completion; before a tee the decoder is shared by
// every branch, so all branches receive decoded samples.
HRESULT InsertDecoder(IMFTopology* topology, Chain& chain,
                      Pipeline& pipeline, IMFMediaType* inputType,
                      IMFMediaType* desiredRaw,
                      IMFMediaType** ppOutputType) {
    ComPtr<IMFTransform> decoder;
    ComPtr<IMFMediaType> decoderOutput;
    HRESULT hr = CreateDecoderForType(inputType, pipeline.video, desiredRaw,
                                      decoder.ReleaseAndGetAddressOf(),
                                      decoderOutput.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    ComPtr<CTopologyNode> decoderNode(
        new CTopologyNode(MF_TOPOLOGY_TRANSFORM_NODE));
    decoderNode->SetObject(decoder.Get());
    decoderNode->SetUINT32(MF_TOPONODE_DECODER, 1);
    topology->AddNode(decoderNode.Get());
    if (chain.upstreamNode) {
        chain.upstreamNode->DisconnectOutput(chain.upstreamOutput);
        chain.upstreamNode->ConnectOutput(chain.upstreamOutput,
                                          decoderNode.Get(), 0);
    }
    decoderNode->ConnectOutput(0, chain.headNode.Get(), 0);
    chain.transforms.push_back(decoder);
    *ppOutputType = decoderOutput.Detach();
    return S_OK;
}

// Set a leaf stream sink's current type to `currentType`; on rejection
// walk the sink's offered types and renegotiate the chain's last
// transform output to match (v3.0 behaviour).
HRESULT SetLeafSinkType(Chain& chain, Pipeline& pipeline,
                        IMFMediaType* currentType,
                        IMFMediaType** ppFinalType) {
    *ppFinalType = nullptr;
    ComPtr<IMFMediaTypeHandler> sinkHandler;
    HRESULT hr = chain.streamSink->GetMediaTypeHandler(
        sinkHandler.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !sinkHandler) {
        *ppFinalType = currentType;
        currentType->AddRef();
        return S_OK;
    }
    hr = sinkHandler->SetCurrentMediaType(currentType);
    if (SUCCEEDED(hr)) {
        *ppFinalType = currentType;
        currentType->AddRef();
        return S_OK;
    }
    GUID major = GUID_NULL, subtype = GUID_NULL;
    TypeMajorSubtype(pipeline.nativeType.Get(), major, subtype);
    for (DWORD i = 0; i < 16; i++) {
        ComPtr<IMFMediaType> candidate;
        if (FAILED(sinkHandler->GetMediaTypeByIndex(
                i, candidate.ReleaseAndGetAddressOf())))
            break;
        GUID candMajor = GUID_NULL, candSubtype = GUID_NULL;
        if (!TypeMajorSubtype(candidate.Get(), candMajor, candSubtype))
            continue;
        if (!IsEqualGUID(candMajor, major)) continue;
        UINT64 frameSize = 0;
        if (SUCCEEDED(currentType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)) &&
            frameSize)
            candidate->SetUINT64(MF_MT_FRAME_SIZE, frameSize);
        UINT32 v = 0;
        if (SUCCEEDED(currentType->GetUINT32(
                MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v)
            candidate->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, v);
        if (SUCCEEDED(currentType->GetUINT32(
                MF_MT_AUDIO_NUM_CHANNELS, &v)) && v)
            candidate->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, v);
        if (!chain.transforms.empty() &&
            FAILED(chain.transforms.back()->SetOutputType(0, candidate.Get(), 0)))
            continue;
        if (SUCCEEDED(sinkHandler->SetCurrentMediaType(candidate.Get()))) {
            *ppFinalType = candidate.Detach();
            return S_OK;
        }
    }
    return MF_E_INVALIDMEDIATYPE;
}

bool LeafAcceptsType(Chain& chain, IMFMediaType* type) {
    if (IsRendererSink(chain.sink.Get())) {
        GUID major = GUID_NULL, subtype = GUID_NULL;
        if (!TypeMajorSubtype(type, major, subtype)) return false;
        bool video = IsEqualGUID(major, MFMediaType_Video) != FALSE;
        return IsRendererRawSubtype(subtype, video);
    }
    ComPtr<IMFMediaTypeHandler> handler;
    if (FAILED(chain.streamSink->GetMediaTypeHandler(
            handler.ReleaseAndGetAddressOf())) || !handler)
        return true;
    ComPtr<IMFMediaType> closest;
    return SUCCEEDED(handler->IsMediaTypeSupported(
        type, closest.ReleaseAndGetAddressOf()));
}
bool AnyLeafNeedsRaw(const std::shared_ptr<Chain>& chain,
                     IMFMediaType* inputType) {
    if (!chain) return false;
    if (chain->IsLeaf()) return !LeafAcceptsType(*chain, inputType);
    for (auto& child : chain->children)
        if (AnyLeafNeedsRaw(child, inputType)) return true;
    return false;
}

// Negotiate types top-down through a chain tree. `inputType` is the type
// entering this segment (native compressed, or a parent transform's
// output). Decoder insertion happens in the highest segment that needs
// it, so a tee shares one decoder across branches.
HRESULT NegotiateChain(IMFTopology* topology, Chain& chain,
                       Pipeline& pipeline, IMFMediaType* inputType,
                       bool insertDecoders) {
    GUID major = GUID_NULL, subtype = GUID_NULL;
    TypeMajorSubtype(inputType, major, subtype);
    bool compressed = !IsRendererRawSubtype(subtype, pipeline.video) &&
                      !IsEqualGUID(subtype, MFVideoFormat_ARGB32);
    ComPtr<IMFMediaType> desiredRaw;
    if (compressed)
        BuildRawType(inputType, pipeline.video,
                     desiredRaw.ReleaseAndGetAddressOf());

    if (!chain.transforms.empty()) {
        ComPtr<IMFMediaType> currentType(inputType);
        currentType->AddRef();
        for (size_t i = 0; i < chain.transforms.size(); i++) {
            bool last = i + 1 == chain.transforms.size();
            ComPtr<IMFMediaType> outputType;
            HRESULT hr = NegotiateTransform(
                chain.transforms[i].Get(), currentType.Get(),
                last && desiredRaw ? desiredRaw.Get() : nullptr,
                pipeline.video, outputType.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
            currentType = outputType;
        }
        if (chain.IsLeaf()) {
            ComPtr<IMFMediaType> finalType;
            HRESULT hr = SetLeafSinkType(chain, pipeline, currentType.Get(),
                                         finalType.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
            pipeline.finalType = finalType;
            GUID fm = GUID_NULL, fs = GUID_NULL;
            if (TypeMajorSubtype(finalType.Get(), fm, fs) &&
                IsRendererRawSubtype(fs, pipeline.video))
                pipeline.outputRaw = true;
            return S_OK;
        }
        for (auto& child : chain.children) {
            HRESULT hr = NegotiateChain(topology, *child, pipeline,
                                        currentType.Get(), insertDecoders);
            if (FAILED(hr)) return hr;
        }
        return S_OK;
    }

    if (!chain.children.empty()) {
        // Tee (or transform-less pass-through to a child segment).
        if (compressed && AnyLeafNeedsRaw(
                std::shared_ptr<Chain>(&chain, [](Chain*) {}), inputType)) {
            if (!insertDecoders) return MF_E_INVALIDMEDIATYPE;
            ComPtr<IMFMediaType> decoderOutput;
            HRESULT hr = InsertDecoder(topology, chain, pipeline, inputType,
                                       desiredRaw.Get(),
                                       decoderOutput.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
            pipeline.outputRaw = true;
            for (auto& child : chain.children) {
                hr = NegotiateChain(topology, *child, pipeline,
                                    decoderOutput.Get(), insertDecoders);
                if (FAILED(hr)) return hr;
            }
            return S_OK;
        }
        for (auto& child : chain.children) {
            HRESULT hr = NegotiateChain(topology, *child, pipeline, inputType,
                                        insertDecoders);
            if (FAILED(hr)) return hr;
        }
        return S_OK;
    }

    // Leaf with no transforms.
    if (compressed && !LeafAcceptsType(chain, inputType)) {
        if (!insertDecoders) return MF_E_INVALIDMEDIATYPE;
        ComPtr<IMFMediaType> decoderOutput;
        HRESULT hr = InsertDecoder(topology, chain, pipeline, inputType,
                                   desiredRaw.Get(),
                                   decoderOutput.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        pipeline.outputRaw = true;
        ComPtr<IMFMediaType> finalType;
        hr = SetLeafSinkType(chain, pipeline, decoderOutput.Get(),
                             finalType.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        pipeline.finalType = finalType;
        return S_OK;
    }
    ComPtr<IMFMediaType> finalType;
    HRESULT hr = SetLeafSinkType(chain, pipeline, inputType,
                                 finalType.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    pipeline.finalType = finalType;
    if (!compressed) pipeline.outputRaw = true;
    return S_OK;
}

// Extract source / presentation descriptor / stream descriptor from a
// source-stream node (standard attributes, or the node object).
HRESULT ExtractSourceNode(IMFTopologyNode* sourceNode, Pipeline& pipeline) {
    ComPtr<IUnknown> sourceUnknown;
    if (SUCCEEDED(sourceNode->GetUnknown(
            MF_TOPONODE_SOURCE, IID_IUnknown,
            (void**)sourceUnknown.ReleaseAndGetAddressOf())) && sourceUnknown)
        sourceUnknown->QueryInterface(
            IID_IMFMediaSource,
            (void**)pipeline.source.ReleaseAndGetAddressOf());
    ComPtr<IUnknown> pdUnknown;
    if (SUCCEEDED(sourceNode->GetUnknown(
            MF_TOPONODE_PRESENTATION_DESCRIPTOR, IID_IUnknown,
            (void**)pdUnknown.ReleaseAndGetAddressOf())) && pdUnknown)
        pdUnknown->QueryInterface(
            IID_IMFPresentationDescriptor,
            (void**)pipeline.presentation.ReleaseAndGetAddressOf());
    ComPtr<IUnknown> sdUnknown;
    if (SUCCEEDED(sourceNode->GetUnknown(
            MF_TOPONODE_STREAM_DESCRIPTOR, IID_IUnknown,
            (void**)sdUnknown.ReleaseAndGetAddressOf())) && sdUnknown)
        sdUnknown->QueryInterface(
            IID_IMFStreamDescriptor,
            (void**)pipeline.streamDescriptor.ReleaseAndGetAddressOf());
    if (!pipeline.source || !pipeline.streamDescriptor) {
        ComPtr<IUnknown> object;
        if (SUCCEEDED(sourceNode->GetObject(object.ReleaseAndGetAddressOf())) &&
            object) {
            if (!pipeline.source)
                object->QueryInterface(
                    IID_IMFMediaSource,
                    (void**)pipeline.source.ReleaseAndGetAddressOf());
            ComPtr<IMFMediaStream> stream;
            if (SUCCEEDED(object->QueryInterface(
                    IID_IMFMediaStream, (void**)stream.ReleaseAndGetAddressOf())) &&
                stream) {
                if (!pipeline.source)
                    stream->GetMediaSource(pipeline.source.ReleaseAndGetAddressOf());
                if (!pipeline.streamDescriptor)
                    stream->GetStreamDescriptor(
                        pipeline.streamDescriptor.ReleaseAndGetAddressOf());
                pipeline.stream = stream;
            }
        }
    }
    if (!pipeline.source || !pipeline.streamDescriptor)
        return MF_E_INVALIDREQUEST;
    if (!pipeline.presentation) {
        HRESULT hr = pipeline.source->CreatePresentationDescriptor(
            pipeline.presentation.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
    }
    pipeline.streamDescriptor->GetStreamIdentifier(&pipeline.streamId);
    UINT64 mediaStart = 0;
    if (SUCCEEDED(sourceNode->GetUINT64(MF_TOPONODE_MEDIASTART, &mediaStart)))
        pipeline.mediaStart = (LONGLONG)mediaStart;
    return S_OK;
}

// Resolve `topology` in place (it must already be a clone the caller owns):
// activate outputs/transforms, insert decoders where a compressed stream
// feeds a renderer (shared before a tee), negotiate types, and return
// pipelines (one per source stream; tee branches share the pipeline).
HRESULT ResolveTopology(IMFTopology* topology, bool insertDecoders,
                        std::vector<std::shared_ptr<Pipeline>>& pipelines) {
    pipelines.clear();
    WORD nodeCount = 0;
    topology->GetNodeCount(&nodeCount);
    std::vector<ComPtr<IMFTopologyNode>> nodes;
    for (WORD i = 0; i < nodeCount; i++) {
        ComPtr<IMFTopologyNode> node;
        if (SUCCEEDED(topology->GetNode(i, node.ReleaseAndGetAddressOf())))
            nodes.push_back(node);
    }
    bool anySource = false;
    for (auto& sourceNode : nodes) {
        MF_TOPOLOGY_TYPE type = MF_TOPOLOGY_MAX;
        sourceNode->GetNodeType(&type);
        if (type != MF_TOPOLOGY_SOURCESTREAM_NODE) continue;
        anySource = true;
        auto pipeline = std::make_shared<Pipeline>();
        HRESULT hr = ExtractSourceNode(sourceNode.Get(), *pipeline);
        if (FAILED(hr)) return hr;
        // One pipeline per source stream: duplicate branches for the same
        // stream must go through a tee node, otherwise the session would
        // request each sample twice from the same stream.
        for (auto& existing : pipelines)
            if (existing->source.Get() == pipeline->source.Get() &&
                existing->streamId == pipeline->streamId)
                return MF_E_INVALIDREQUEST;

        ComPtr<IMFMediaTypeHandler> sourceHandler;
        hr = pipeline->streamDescriptor->GetMediaTypeHandler(
            sourceHandler.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        hr = sourceHandler->GetCurrentMediaType(
            pipeline->nativeType.ReleaseAndGetAddressOf());
        if (FAILED(hr))
            hr = sourceHandler->GetMediaTypeByIndex(
                0, pipeline->nativeType.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        GUID major = GUID_NULL, subtype = GUID_NULL;
        if (!TypeMajorSubtype(pipeline->nativeType.Get(), major, subtype))
            return MF_E_INVALIDMEDIATYPE;
        pipeline->video = IsEqualGUID(major, MFMediaType_Video) != FALSE;
        if (!pipeline->video && !IsEqualGUID(major, MFMediaType_Audio))
            return MF_E_INVALIDMEDIATYPE;

        ComPtr<IMFTopologyNode> downstream;
        DWORD inputIndex = 0;
        hr = sourceNode->GetOutput(0, downstream.ReleaseAndGetAddressOf(),
                                   &inputIndex);
        if (FAILED(hr) || !downstream) {
            sourceNode->SetUINT32(MF_TOPONODE_ERRORCODE,
                                  (UINT32)MF_E_INVALIDREQUEST);
            return MF_E_INVALIDREQUEST;
        }
        hr = BuildChain(downstream.Get(), sourceNode.Get(), 0, 0,
                        pipeline->root);
        if (FAILED(hr)) return hr;
        hr = NegotiateChain(topology, *pipeline->root, *pipeline,
                            pipeline->nativeType.Get(), insertDecoders);
        if (FAILED(hr)) return hr;
        pipelines.push_back(pipeline);
    }
    if (!anySource || pipelines.empty()) return MF_E_INVALIDREQUEST;
    topology->SetUINT32(MF_TOPOLOGY_RESOLUTION_STATUS,
                        MF_TOPOLOGY_RESOLUTION_SUCCEEDED);
    return S_OK;
}

class CTopoLoader : public IMFTopoLoader, public RefCounted {
public:
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE Load(IMFTopology* input, IMFTopology** ppOutput,
                                   IMFTopology* /*current*/) override {
        if (!input || !ppOutput) return E_POINTER;
        *ppOutput = nullptr;
        ComPtr<CTopology> full(new CTopology());
        HRESULT hr = full->CloneFrom(input);
        if (FAILED(hr)) return hr;
        std::vector<std::shared_ptr<Pipeline>> pipelines;
        hr = ResolveTopology(full.Get(), true, pipelines);
        if (FAILED(hr)) return hr;
        *ppOutput = full.Detach();
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CTopoLoader::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFTopoLoader)) {
        *ppv = static_cast<IMFTopoLoader*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CTopoLoader::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CTopoLoader::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

} // namespace

// Private session<->sequencer interface. External linkage (shim::), NOT
// the anonymous namespace below: the session obtains it by QueryInterface
// (a void* round-trip), and an internal-linkage pure-virtual interface
// lets GCC -O2/-O3 assume every derivation is visible here and
// devirtualize calls to __cxa_pure_virtual (weak undefined = address 0)
// -- the root cause of the -O3 session-test crash fixed in v3.2.0 (see
// shim_test.cpp / mf_capture.cpp). The implementation is in this TU
// today, but external linkage keeps the ordinary vtable call regardless.
struct IStarSequencerInternal : IUnknown {
    // Segment after `currentId`: its PD (for MENewPresentation) and id.
    virtual HRESULT STDMETHODCALLTYPE NextSegment(
        DWORD currentId, IMFPresentationDescriptor** ppPd,
        DWORD* nextId) = 0;
    virtual BOOL STDMETHODCALLTYPE IsLastSegment(DWORD id) = 0;
    virtual LONGLONG STDMETHODCALLTYPE SegmentDuration(DWORD id) = 0;
    virtual void STDMETHODCALLTYPE NotifySegmentStarted(DWORD id) = 0;
    virtual void STDMETHODCALLTYPE NotifySegmentEnded(DWORD id) = 0;
};

namespace {

// ============================================================================
// Sequencer source (MFCreateSequencerSource)
// ============================================================================
// Playlist of segment topologies. The application appends partial
// topologies (one per segment, source nodes carrying
// MF_TOPONODE_SOURCE / _PRESENTATION_DESCRIPTOR / _STREAM_DESCRIPTOR),
// flags the last one SequencerTopologyFlags_Last, then queues segment
// topologies on the media session: the first via
// IMFMediaSourceTopologyProvider::GetMediaSourceTopology, later ones in
// response to MENewPresentation (queued by the session when a segment
// starts and a next segment exists). The session prerolls (resolves) a
// queued segment while the current one plays and transitions on a
// continuous presentation clock with per-segment timestamp offsets --
// gapless-ish: no clock reset and renderer sinks are reused when the
// application reuses their activates, but there is no sample-accurate
// preroll of the next segment's decoders (they start at the transition).
//
// Topologies handed out by GetMediaSourceTopology carry a private
// attribute identifying this sequencer so the session can drive segment
// transitions; source nodes carry MF_TOPONODE_SEQUENCE_ELEMENTID.
const GUID kAttrSequencerSource =
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x13}};
// Private session<->sequencer interface (same translation unit).
// {9B4E2A11-7C3F-4D88-A612-3E91F0B4C814}
const IID kIidSequencerInternal =
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x14}};
// IStarSequencerInternal is defined at external linkage (shim::) above
// the sequencer anonymous namespace; see the comment there.

class CSequencerSource : public IMFSequencerSource,
                         public IMFMediaSource,
                         public IMFMediaSourceTopologyProvider,
                         public IMFMediaSourcePresentationProvider,
                         public IStarSequencerInternal,
                         public RefCounted {
    struct Segment {
        DWORD id = 0;
        ComPtr<IMFTopology> topology; // stored clone
        DWORD flags = 0;
        ComPtr<IMFPresentationDescriptor> pd;
        LONGLONG duration = -1; // 100 ns, -1 unknown
        std::vector<ComPtr<IMFMediaSource>> sources;
    };
    ComPtr<CEventQueue> m_queue;
    std::vector<Segment> m_segments;
    DWORD m_nextId = 1;
    DWORD m_currentId = 0;
    bool m_shutdown = false;
    ComPtr<IMFPresentationClock> m_clock;
    mutable std::mutex m_lock;

    // Validate a segment topology and extract PD/duration/sources.
    // `stored` receives the clone kept by the sequencer.
    HRESULT PrepareSegment(IMFTopology* topology, DWORD id, Segment& segment) {
        ComPtr<CTopology> clone(new CTopology());
        HRESULT hr = clone->CloneFrom(topology);
        if (FAILED(hr)) return hr;
        WORD count = 0;
        clone->GetNodeCount(&count);
        bool anySource = false;
        for (WORD i = 0; i < count; i++) {
            ComPtr<IMFTopologyNode> node;
            if (FAILED(clone->GetNode(i, node.ReleaseAndGetAddressOf())))
                continue;
            MF_TOPOLOGY_TYPE type = MF_TOPOLOGY_MAX;
            node->GetNodeType(&type);
            if (type != MF_TOPOLOGY_SOURCESTREAM_NODE) continue;
            anySource = true;
            ComPtr<IUnknown> source, pd, sd;
            if (FAILED(node->GetUnknown(
                    MF_TOPONODE_SOURCE, IID_IUnknown,
                    (void**)source.ReleaseAndGetAddressOf())) || !source ||
                FAILED(node->GetUnknown(
                    MF_TOPONODE_PRESENTATION_DESCRIPTOR, IID_IUnknown,
                    (void**)pd.ReleaseAndGetAddressOf())) || !pd ||
                FAILED(node->GetUnknown(
                    MF_TOPONODE_STREAM_DESCRIPTOR, IID_IUnknown,
                    (void**)sd.ReleaseAndGetAddressOf())) || !sd)
                return MF_E_ATTRIBUTENOTFOUND;
            node->SetUINT32(MF_TOPONODE_SEQUENCE_ELEMENTID, id);
            if (!segment.pd)
                pd->QueryInterface(
                    IID_IMFPresentationDescriptor,
                    (void**)segment.pd.ReleaseAndGetAddressOf());
            ComPtr<IMFMediaSource> mediaSource;
            if (SUCCEEDED(source->QueryInterface(
                    IID_IMFMediaSource,
                    (void**)mediaSource.ReleaseAndGetAddressOf())) &&
                mediaSource &&
                std::find_if(segment.sources.begin(), segment.sources.end(),
                             [&](const ComPtr<IMFMediaSource>& s) {
                                 return s.Get() == mediaSource.Get();
                             }) == segment.sources.end())
                segment.sources.push_back(mediaSource);
        }
        if (!anySource) return MF_E_INVALIDREQUEST;
        if (segment.pd) {
            UINT64 duration = 0;
            if (SUCCEEDED(segment.pd->GetUINT64(MF_PD_DURATION, &duration)) &&
                duration > 0)
                segment.duration = (LONGLONG)duration;
        }
        segment.id = id;
        segment.topology = ComPtr<IMFTopology>(clone.Get());
        segment.topology->AddRef();
        return S_OK;
    }
    Segment* FindLocked(DWORD id) {
        for (auto& segment : m_segments)
            if (segment.id == id) return &segment;
        return nullptr;
    }
    // Match a PD to a segment: identity first, then shared stream
    // descriptors (a PD created separately from the same native source).
    Segment* FindByPdLocked(IMFPresentationDescriptor* pd) {
        if (!pd) return nullptr;
        for (auto& segment : m_segments)
            if (segment.pd.Get() == pd) return &segment;
        DWORD count = 0;
        pd->GetStreamDescriptorCount(&count);
        for (auto& segment : m_segments) {
            if (!segment.pd) continue;
            DWORD segCount = 0;
            segment.pd->GetStreamDescriptorCount(&segCount);
            if (segCount != count || count == 0) continue;
            bool match = true;
            for (DWORD i = 0; i < count && match; i++) {
                BOOL selA = FALSE, selB = FALSE;
                ComPtr<IMFStreamDescriptor> a, b;
                if (FAILED(pd->GetStreamDescriptorByIndex(
                        i, &selA, a.ReleaseAndGetAddressOf())) ||
                    FAILED(segment.pd->GetStreamDescriptorByIndex(
                        i, &selB, b.ReleaseAndGetAddressOf())) ||
                    a.Get() != b.Get())
                    match = false;
            }
            if (match) return &segment;
        }
        return nullptr;
    }
    HRESULT HandOutTopologyLocked(Segment& segment, IMFTopology** ppTopology) {
        ComPtr<CTopology> clone(new CTopology());
        HRESULT hr = clone->CloneFrom(segment.topology.Get());
        if (FAILED(hr)) return hr;
        clone->SetUnknown(kAttrSequencerSource,
                          static_cast<IUnknown*>(
                              static_cast<IMFSequencerSource*>(this)));
        *ppTopology = clone.Detach();
        return S_OK;
    }
    void QueueNewPresentationLocked(Segment& next) {
        PROPVARIANT pv; PropVariantInit(&pv);
        pv.vt = VT_UNKNOWN;
        pv.punkVal = next.pd.Get();
        m_queue->QueueEventParams(MENewPresentation, GUID_NULL, S_OK, &pv);
    }
public:
    CSequencerSource() : m_queue(new CEventQueue()) {}
    SHIM_IUNKNOWN_DECL;

    // ---- IMFSequencerSource ----
    HRESULT STDMETHODCALLTYPE AppendTopology(IMFTopology* topology,
                                             DWORD flags,
                                             MFSequencerElementId* pdwId) override {
        if (!topology || !pdwId) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        Segment segment;
        segment.flags = flags;
        HRESULT hr = PrepareSegment(topology, m_nextId, segment);
        if (FAILED(hr)) return hr;
        *pdwId = m_nextId++;
        m_segments.push_back(std::move(segment));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DeleteTopology(MFSequencerElementId id) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        auto it = std::find_if(m_segments.begin(), m_segments.end(),
                               [&](const Segment& s) { return s.id == id; });
        if (it == m_segments.end()) return MF_E_NOT_FOUND;
        m_segments.erase(it);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPresentationContext(
        IMFPresentationDescriptor* pd, MFSequencerElementId* pdwId,
        IMFTopology** ppTopology) override {
        if (!pd) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        Segment* segment = FindByPdLocked(pd);
        if (!segment) return E_INVALIDARG;
        if (pdwId) *pdwId = segment->id;
        if (ppTopology) return HandOutTopologyLocked(*segment, ppTopology);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE UpdateTopology(MFSequencerElementId id,
                                             IMFTopology* topology) override {
        if (!topology) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        Segment* existing = FindLocked(id);
        if (!existing) return MF_E_NOT_FOUND;
        Segment segment;
        segment.flags = existing->flags;
        HRESULT hr = PrepareSegment(topology, id, segment);
        if (FAILED(hr)) return hr;
        *existing = std::move(segment);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE UpdateTopologyFlags(MFSequencerElementId id,
                                                  DWORD flags) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        Segment* segment = FindLocked(id);
        if (!segment) return MF_E_NOT_FOUND;
        segment->flags = flags;
        return S_OK;
    }

    // ---- IMFMediaSourceTopologyProvider ----
    HRESULT STDMETHODCALLTYPE GetMediaSourceTopology(
        IMFPresentationDescriptor* pd, IMFTopology** ppTopology) override {
        if (!pd || !ppTopology) return E_POINTER;
        *ppTopology = nullptr;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        Segment* segment = FindByPdLocked(pd);
        if (!segment) return E_INVALIDARG;
        return HandOutTopologyLocked(*segment, ppTopology);
    }

    // ---- IMFMediaSourcePresentationProvider ----
    HRESULT STDMETHODCALLTYPE SetPresentationClock(
        IMFPresentationClock* clock) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_clock.Reset();
        if (clock) {
            m_clock = ComPtr<IMFPresentationClock>(clock);
            m_clock->AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE NotifyPresentationEnd(
        IMFPresentationDescriptor* pd) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        Segment* segment = FindByPdLocked(pd);
        if (!segment) return E_INVALIDARG;
        NotifySegmentEnded(segment->id);
        return S_OK;
    }

    // ---- IStarSequencerInternal (session drive) ----
    HRESULT STDMETHODCALLTYPE NextSegment(
        DWORD currentId, IMFPresentationDescriptor** ppPd,
        DWORD* nextId) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        for (size_t i = 0; i < m_segments.size(); i++) {
            if (m_segments[i].id != currentId) continue;
            if (i + 1 >= m_segments.size()) return MF_E_NOT_FOUND;
            if (ppPd) {
                *ppPd = m_segments[i + 1].pd.Get();
                if (*ppPd) (*ppPd)->AddRef();
            }
            if (nextId) *nextId = m_segments[i + 1].id;
            return S_OK;
        }
        return MF_E_NOT_FOUND;
    }
    BOOL STDMETHODCALLTYPE IsLastSegment(DWORD id) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        Segment* segment = FindLocked(id);
        if (!segment) return TRUE;
        if (segment->flags & SequencerTopologyFlags_Last) return TRUE;
        return (!m_segments.empty() && m_segments.back().id == id &&
                (segment->flags & SequencerTopologyFlags_Last))
                   ? TRUE : FALSE;
    }
    LONGLONG STDMETHODCALLTYPE SegmentDuration(DWORD id) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        Segment* segment = FindLocked(id);
        return segment ? segment->duration : -1;
    }
    void STDMETHODCALLTYPE NotifySegmentStarted(DWORD id) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_currentId = id;
        // Preroll hint for the following segment, if any.
        for (size_t i = 0; i < m_segments.size(); i++)
            if (m_segments[i].id == id && i + 1 < m_segments.size())
                QueueNewPresentationLocked(m_segments[i + 1]);
    }
    void STDMETHODCALLTYPE NotifySegmentEnded(DWORD id) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        PROPVARIANT pv; PropVariantInit(&pv);
        pv.vt = VT_UI4; pv.ulVal = id;
        m_queue->QueueEventParams(MEEndOfPresentationSegment, GUID_NULL,
                                  S_OK, &pv);
    }

    // ---- IMFMediaSource ----
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags,
                                       IMFMediaEvent** ppEvent) override {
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
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type,
                                         REFGUID extended, HRESULT status,
                                         const PROPVARIANT* value) override {
        return m_queue->QueueEventParams(type, extended, status, value);
    }
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* characteristics) override {
        if (!characteristics) return E_POINTER;
        *characteristics = MFMEDIASOURCE_CAN_SEEK | MFMEDIASOURCE_CAN_PAUSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(
        IMFPresentationDescriptor** ppPd) override {
        if (!ppPd) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        Segment* segment = FindLocked(m_currentId);
        if (!segment && !m_segments.empty()) segment = &m_segments.front();
        if (!segment || !segment->pd) return MF_E_NOT_INITIALIZED;
        return segment->pd->Clone(ppPd);
    }
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor* pd,
                                    const GUID* timeFormat,
                                    const PROPVARIANT* startPosition) override {
        if (timeFormat && !IsEqualGUID(*timeFormat, GUID_NULL))
            return MF_E_UNSUPPORTED_TIME_FORMAT;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        if (pd) {
            Segment* segment = FindByPdLocked(pd);
            if (segment) m_currentId = segment->id;
        }
        // Transport is driven by the media session through the segment
        // topologies; the sequencer source itself only tracks state.
        PROPVARIANT pv; PropVariantInit(&pv);
        if (startPosition) PropVariantCopy(&pv, startPosition);
        m_queue->QueueEventParams(MESourceStarted, GUID_NULL, S_OK, &pv);
        PropVariantClear(&pv);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        m_queue->QueueEventParams(MESourceStopped, GUID_NULL, S_OK, nullptr);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        m_queue->QueueEventParams(MESourcePaused, GUID_NULL, S_OK, nullptr);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        std::vector<ComPtr<IMFMediaSource>> sources;
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            if (m_shutdown) return MF_E_SHUTDOWN;
            m_shutdown = true;
            for (auto& segment : m_segments)
                for (auto& source : segment.sources)
                    if (std::find_if(sources.begin(), sources.end(),
                                     [&](const ComPtr<IMFMediaSource>& s) {
                                         return s.Get() == source.Get();
                                     }) == sources.end())
                        sources.push_back(source);
            m_segments.clear();
        }
        for (auto& source : sources) source->Shutdown();
        m_queue->Shutdown();
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CSequencerSource::QueryInterface(REFIID riid,
                                                           void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IStarSequencerSource)) {
        *ppv = static_cast<IMFSequencerSource*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
        IsEqualGUID(riid, IID_IMFMediaSource)) {
        *ppv = static_cast<IMFMediaSource*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IStarMediaSourceTopologyProvider)) {
        *ppv = static_cast<IMFMediaSourceTopologyProvider*>(this);
        AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IStarMediaSourcePresentationProvider)) {
        *ppv = static_cast<IMFMediaSourcePresentationProvider*>(this);
        AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, kIidSequencerInternal)) {
        *ppv = static_cast<IStarSequencerInternal*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CSequencerSource::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CSequencerSource::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

} // namespace

namespace {

// ============================================================================
// Media session
// ============================================================================
class CMediaSession;

class CRateControl : public IMFRateControl, public IMFRateSupport, public RefCounted {
    CMediaSession* m_session = nullptr; // weak; session owns this object
public:
    explicit CRateControl(CMediaSession* session) : m_session(session) {}
    void DetachSession() { m_session = nullptr; }
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE SetRate(BOOL thin, float rate) override; // below
    HRESULT STDMETHODCALLTYPE GetRate(BOOL* thin, float* rate) override; // below
    // Forward 0.25x-4x, scrubbing at rate 0 (thinning), and reverse
    // -0.25x..-4x by seek-back frame stepping (see CMediaSession).
    HRESULT STDMETHODCALLTYPE GetSlowestRate(MFRATE_DIRECTION direction,
                                             BOOL thin, float* rate) override {
        if (!rate) return E_POINTER;
        if (direction == MFRATE_REVERSE) { *rate = -0.25f; return S_OK; }
        *rate = thin ? 0.0f : 0.25f;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFastestRate(MFRATE_DIRECTION direction, BOOL,
                                             float* rate) override {
        if (!rate) return E_POINTER;
        *rate = direction == MFRATE_REVERSE ? -4.0f : 4.0f;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE IsRateSupported(BOOL thin, float rate,
                                              float* nearest) override {
        float clamped;
        if (rate == 0.0f) {
            if (nearest) *nearest = thin ? 0.0f : 0.25f;
            return thin ? S_OK : MF_E_UNSUPPORTED_RATE;
        } else if (rate > 0.0f) {
            clamped = std::min(4.0f, std::max(0.25f, rate));
        } else {
            clamped = std::max(-4.0f, std::min(-0.25f, rate));
        }
        if (nearest) *nearest = clamped;
        return clamped == rate ? S_OK : MF_E_UNSUPPORTED_RATE;
    }
};
HRESULT STDMETHODCALLTYPE CRateControl::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFRateControl)) {
        *ppv = static_cast<IMFRateControl*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFRateSupport)) {
        *ppv = static_cast<IMFRateSupport*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CRateControl::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CRateControl::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

class CMediaSession : public IMFMediaSession, public IMFGetService, public RefCounted {
    struct QueuedTopology {
        ComPtr<IMFTopology> full;
        std::vector<std::shared_ptr<Pipeline>> pipelines;
        ComPtr<IStarSequencerInternal> sequencer;
        DWORD segmentId = 0;
        bool hasSegment = false;
    };
    ComPtr<CEventQueue> m_queue;
    ComPtr<CPresentationClock> m_clock;
    ComPtr<CRateControl> m_rateControl;
    ComPtr<IMFAttributes> m_configuration;
    ComPtr<IMFTopology> m_fullTopology;
    std::vector<std::shared_ptr<Pipeline>> m_pipelines;
    std::vector<QueuedTopology> m_pending; // queued segment topologies
    ComPtr<IStarSequencerInternal> m_sequencer;
    DWORD m_segmentId = 0;
    bool m_hasSegment = false;
    DWORD m_newPresentationFor = 0; // next-segment id already announced
    LONGLONG m_segmentOffset = 0;   // presentation time of segment start
    enum class State { Stopped, Started, Paused, Closed, Shutdown } m_state =
        State::Stopped;
    std::mutex m_lock;
    std::thread m_pumpThread;
    std::atomic<bool> m_stopPump{false};
    std::atomic<bool> m_pumpRunning{false};
    std::atomic<bool> m_paused{false};
    bool m_ended = false;
    bool m_segmentStartedOnce = false;
    // Rate / scrubbing / reverse stepping.
    float m_rate = 1.0f;
    bool m_thin = false;
    std::atomic<bool> m_scrubbing{false}; // rate 0 or reverse stepping
    std::atomic<bool> m_scrubActive{false}; // pump presenting one frame
    std::atomic<bool> m_scrubPresented{false};
    std::atomic<LONGLONG> m_scrubTarget{0};
    bool m_scrubQueueComplete = true;
    bool m_sourceStale = false; // cache-served scrub; source needs re-seek
    std::thread m_reverseThread;
    std::mutex m_reverseMutex;
    std::atomic<bool> m_reverseStop{false};
    std::atomic<bool> m_reverseRunning{false};
    // Decoded video frame cache for scrub-back / reverse stepping.
    struct CachedFrame {
        LONGLONG time = 0; // presentation time (segment offset included)
        LONGLONG duration = 0;
        ComPtr<IMFSample> sample; // segment-local sample time
        DWORD bytes = 0;
    };
    std::deque<CachedFrame> m_frameCache;
    std::mutex m_cacheLock;
    UINT64 m_cacheBytes = 0;

    static HRESULT CloneSample(IMFSample* sample, IMFSample** ppClone) {
        ComPtr<IMFSample> clone;
        HRESULT hr = CreateSample(clone.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        LONGLONG time = 0, duration = 0;
        if (SUCCEEDED(sample->GetSampleTime(&time)))
            clone->SetSampleTime(time);
        if (SUCCEEDED(sample->GetSampleDuration(&duration)))
            clone->SetSampleDuration(duration);
        DWORD flags = 0;
        if (SUCCEEDED(sample->GetSampleFlags(&flags)))
            clone->SetSampleFlags(flags);
        DWORD bufferCount = 0;
        sample->GetBufferCount(&bufferCount);
        for (DWORD i = 0; i < bufferCount; i++) {
            ComPtr<IMFMediaBuffer> buffer;
            if (SUCCEEDED(sample->GetBufferByIndex(
                    i, buffer.ReleaseAndGetAddressOf())))
                clone->AddBuffer(buffer.Get()); // shared, refcounted
        }
        UINT32 attrCount = 0;
        if (SUCCEEDED(sample->GetCount(&attrCount))) {
            for (UINT32 i = 0; i < attrCount; i++) {
                GUID key = GUID_NULL;
                PROPVARIANT pv; PropVariantInit(&pv);
                if (SUCCEEDED(sample->GetItemByIndex(i, &key, &pv))) {
                    clone->SetItem(key, pv);
                    PropVariantClear(&pv);
                }
            }
        }
        *ppClone = clone.Detach();
        return S_OK;
    }
    void CacheFrame(IMFSample* sample, LONGLONG presentationTime) {
        ComPtr<IMFSample> clone;
        if (FAILED(CloneSample(sample, clone.ReleaseAndGetAddressOf())))
            return;
        CachedFrame frame;
        frame.time = presentationTime;
        LONGLONG duration = 0;
        if (SUCCEEDED(sample->GetSampleDuration(&duration)))
            frame.duration = duration;
        sample->GetTotalLength(&frame.bytes);
        frame.sample = clone;
        std::lock_guard<std::mutex> lock_(m_cacheLock);
        for (auto& existing : m_frameCache) {
            if (existing.time == frame.time) {
                m_cacheBytes -= existing.bytes;
                existing = std::move(frame);
                m_cacheBytes += existing.bytes;
                return;
            }
        }
        m_cacheBytes += frame.bytes;
        m_frameCache.push_back(std::move(frame));
        // Bounded: ~5 s at 30 fps or 128 MiB, whichever comes first.
        while (m_frameCache.size() > 150 || m_cacheBytes > 128ull * 1024 * 1024) {
            m_cacheBytes -= m_frameCache.front().bytes;
            m_frameCache.pop_front();
        }
    }
    bool FindCachedFrame(LONGLONG pos, ComPtr<IMFSample>& outSample,
                         LONGLONG& outTime) {
        std::lock_guard<std::mutex> lock_(m_cacheLock);
        for (auto it = m_frameCache.rbegin(); it != m_frameCache.rend(); ++it) {
            LONGLONG duration = it->duration > 0 ? it->duration : 333333;
            if (pos >= it->time && pos < it->time + duration) {
                outSample = it->sample;
                outTime = it->time;
                return true;
            }
        }
        return false;
    }
    LONGLONG VideoFrameDuration() {
        for (auto& pipeline : m_pipelines) {
            if (!pipeline->video || !pipeline->nativeType) continue;
            UINT64 rate = 0;
            if (SUCCEEDED(pipeline->nativeType->GetUINT64(MF_MT_FRAME_RATE,
                                                          &rate)) &&
                rate) {
                UINT32 num = (UINT32)(rate >> 32), den = (UINT32)rate;
                if (num && den) return (LONGLONG)10000000 * den / num;
            }
        }
        return 10000000 / 30;
    }

    // Deliver one decoded sample to a leaf sink, applying thinning
    // (renderer leaves only) and the sequencer segment time offset.
    HRESULT LeafDeliver(Chain& chain, Pipeline& pipeline, IMFSample* sample) {
        bool renderer = IsRendererSink(chain.sink.Get());
        if (m_scrubbing && !renderer)
            return S_OK; // scrub/reverse frames go to renderers only
        if (renderer && m_thin && m_rate >= 1.5f) {
            if (!pipeline.video && m_rate >= 2.0f)
                return S_OK; // thinned fast-forward mutes audio
            if (pipeline.video) {
                UINT64 keepEvery = (UINT64)std::ceil(m_rate);
                if (keepEvery > 1 && (chain.thinCounter++ % keepEvery) != 0)
                    return S_OK;
            }
        }
        if (pipeline.timeOffset == 0)
            return chain.streamSink->ProcessSample(sample);
        ComPtr<IMFSample> shifted;
        HRESULT hr = CloneSample(sample, shifted.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        LONGLONG time = 0;
        if (SUCCEEDED(sample->GetSampleTime(&time)))
            shifted->SetSampleTime(time + pipeline.timeOffset);
        return chain.streamSink->ProcessSample(shifted.Get());
    }

    // Push samples through a chain segment: its transforms, then tee
    // fan-out (each branch gets its own sample wrapper sharing the
    // refcounted buffers) or the leaf sink. Tee delivery is synchronous
    // in branch order: a slow branch backpressures the pump (and thus
    // the source requests) and no samples are dropped at the tee; a
    // branch whose sink returns an error is isolated (counted in
    // branchDropped) and the other branches still receive the sample.
    HRESULT DeliverToChain(Chain& chain, Pipeline& pipeline,
                           std::vector<ComPtr<IMFSample>> current, bool isRoot,
                           bool drainAfter) {
        for (size_t t = 0; t < chain.transforms.size(); t++) {
            auto& transform = chain.transforms[t];
            std::vector<ComPtr<IMFSample>> next;
            for (auto& input : current) {
                HRESULT hr = transform->ProcessInput(0, input.Get(), 0);
                if (hr == MF_E_NOTACCEPTING) {
                    hr = DrainTransform(transform.Get(), next);
                    if (SUCCEEDED(hr))
                        hr = transform->ProcessInput(0, input.Get(), 0);
                }
                if (FAILED(hr)) return hr;
                hr = DrainTransform(transform.Get(), next);
                if (FAILED(hr)) return hr;
            }
            if (drainAfter) {
                transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
                DrainTransform(transform.Get(), next);
            }
            current = std::move(next);
            if (current.empty() && !drainAfter)
                return S_OK; // decoder buffering (B-frames)
        }
        if (isRoot && pipeline.video && pipeline.outputRaw) {
            // Cache decoded frames (including those decoded while
            // scrubbing toward a target) for scrub-back/reverse steps.
            for (auto& output : current) {
                LONGLONG time = 0;
                if (SUCCEEDED(output->GetSampleTime(&time)))
                    CacheFrame(output.Get(), time + pipeline.timeOffset);
            }
        }
        if (m_scrubActive && pipeline.video) {
            // Present exactly the first frame at/after the scrub target.
            LONGLONG target = m_scrubTarget;
            LONGLONG frameDur = VideoFrameDuration();
            std::vector<ComPtr<IMFSample>> picked;
            for (auto& output : current) {
                LONGLONG time = 0;
                if (FAILED(output->GetSampleTime(&time))) continue;
                if (time + pipeline.timeOffset >= target - frameDur / 2) {
                    ComPtr<IMFSample> adjusted;
                    if (SUCCEEDED(CloneSample(
                            output.Get(), adjusted.ReleaseAndGetAddressOf()))) {
                        // Present at the frozen clock time so the EVR
                        // scheduler does not wait for a clock that is
                        // not advancing (rate 0).
                        adjusted->SetSampleTime(target - pipeline.timeOffset);
                        picked.push_back(adjusted);
                    }
                    break;
                }
            }
            if (picked.empty()) return S_OK; // still decoding toward target
            current = std::move(picked);
            m_scrubPresented = true;
        }
        if (!chain.children.empty()) {
            HRESULT firstError = S_OK;
            for (auto& child : chain.children) {
                std::vector<ComPtr<IMFSample>> clones;
                for (auto& output : current) {
                    ComPtr<IMFSample> clone;
                    if (SUCCEEDED(CloneSample(
                            output.Get(), clone.ReleaseAndGetAddressOf())))
                        clones.push_back(clone);
                }
                HRESULT hr = DeliverToChain(*child, pipeline, clones, false,
                                            drainAfter);
                if (FAILED(hr) && !m_stopPump) {
                    // Branch isolation: count and keep fanning out.
                    chain.branchDropped += current.size();
                    if (SUCCEEDED(firstError)) firstError = hr;
                }
            }
            // A single-child pass-through propagates errors; a real tee
            // (>= 2 branches) isolates them.
            return chain.children.size() >= 2 ? S_OK : firstError;
        }
        for (auto& output : current) {
            if (m_stopPump) return MF_E_SHUTDOWN;
            HRESULT hr = LeafDeliver(chain, pipeline, output.Get());
            if (FAILED(hr) && !m_stopPump) return hr;
        }
        return S_OK;
    }
    HRESULT DeliverSample(Pipeline& pipeline, IMFSample* sample) {
        ComPtr<IMFSample> held(sample); held->AddRef();
        return DeliverToChain(*pipeline.root, pipeline, {held}, true, false);
    }
    HRESULT DrainTransform(IMFTransform* transform,
                           std::vector<ComPtr<IMFSample>>& out) {
        for (int guard = 0; guard < 256; guard++) {
            MFT_OUTPUT_DATA_BUFFER buffer{};
            buffer.dwStreamID = 0;
            MFT_OUTPUT_STREAM_INFO info{};
            bool provides = SUCCEEDED(transform->GetOutputStreamInfo(0, &info)) &&
                            (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES);
            ComPtr<IMFSample> allocated;
            if (!provides) {
                HRESULT hr = CreateSample(allocated.ReleaseAndGetAddressOf());
                if (FAILED(hr)) return hr;
                DWORD size = info.cbSize ? info.cbSize : 1024 * 1024;
                ComPtr<IMFMediaBuffer> mediaBuffer;
                hr = CreateMemoryBuffer(size, 0,
                                        mediaBuffer.ReleaseAndGetAddressOf());
                if (FAILED(hr)) return hr;
                allocated->AddBuffer(mediaBuffer.Get());
                buffer.pSample = allocated.Get();
            }
            DWORD status = 0;
            HRESULT hr = transform->ProcessOutput(0, 1, &buffer, &status);
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return S_OK;
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                ComPtr<IMFMediaType> newType;
                if (FAILED(transform->GetOutputAvailableType(
                        0, 0, newType.ReleaseAndGetAddressOf())))
                    return hr;
                hr = transform->SetOutputType(0, newType.Get(), 0);
                if (FAILED(hr)) return hr;
                continue;
            }
            if (FAILED(hr)) return hr;
            if (buffer.pSample) {
                ComPtr<IMFSample> sample(buffer.pSample);
                if (!provides) sample->AddRef();
                out.push_back(sample);
            }
            if (buffer.pEvents) buffer.pEvents->Release();
        }
        return S_OK;
    }
    void FlushPipeline(Pipeline& pipeline, bool drain) {
        if (drain) {
            DeliverToChain(*pipeline.root, pipeline, {}, true, true);
        } else {
            ForEachChain(pipeline.root, [](Chain& chain) {
                for (auto& transform : chain.transforms)
                    transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
            });
        }
    }
    void FlushAllSinks(const std::vector<std::shared_ptr<Pipeline>>& pipelines) {
        for (auto& pipeline : pipelines)
            ForEachChain(pipeline->root, [](Chain& chain) {
                if (chain.streamSink) chain.streamSink->Flush();
            });
    }

    void PumpLoop() {
        m_pumpRunning = true;
        struct Guard {
            CMediaSession* self;
            ~Guard() { self->m_pumpRunning = false; }
        } guard{this};
        while (!m_stopPump) {
            if (m_paused && !m_scrubActive) {
                Sleep(5);
                continue;
            }
            bool progress = false;
            bool allEos = !m_pipelines.empty();
            for (auto& pipelinePtr : m_pipelines) {
                Pipeline& pipeline = *pipelinePtr;
                if (pipeline.eos) continue;
                allEos = false;
                if (!pipeline.stream) continue;
                if (!pipeline.requested) {
                    HRESULT hr = pipeline.stream->RequestSample(nullptr);
                    if (SUCCEEDED(hr)) pipeline.requested = true;
                    else if (!m_paused && !m_stopPump) Sleep(1);
                }
                ComPtr<IMFMediaEvent> event;
                while (SUCCEEDED(pipeline.stream->GetEvent(
                           MF_EVENT_FLAG_NO_WAIT, event.ReleaseAndGetAddressOf()))) {
                    progress = true;
                    MediaEventType type = MEUnknown;
                    event->GetType(&type);
                    if (type == MEMediaSample) {
                        pipeline.requested = false;
                        PROPVARIANT pv; PropVariantInit(&pv);
                        if (SUCCEEDED(event->GetValue(&pv)) &&
                            pv.vt == VT_UNKNOWN && pv.punkVal) {
                            ComPtr<IMFSample> sample;
                            if (SUCCEEDED(pv.punkVal->QueryInterface(
                                    IID_IMFSample,
                                    (void**)sample.ReleaseAndGetAddressOf()))) {
                                if (m_scrubbing && !pipeline.video) {
                                    // Audio is discarded while scrubbing.
                                } else {
                                    HRESULT hr = DeliverSample(pipeline,
                                                               sample.Get());
                                    if (FAILED(hr) && !m_stopPump) {
                                        m_queue->QueueEventParams(
                                            MEError, GUID_NULL, hr, nullptr);
                                        m_stopPump = true;
                                    }
                                }
                                if (m_scrubPresented.exchange(false)) {
                                    m_scrubActive = false;
                                    m_paused = true; // hold the scrub frame
                                    if (m_scrubQueueComplete)
                                        QueueSessionEventI8(
                                            m_queue.Get(),
                                            MESessionScrubSampleComplete,
                                            m_scrubTarget);
                                }
                            }
                        }
                        PropVariantClear(&pv);
                    } else if (type == MEEndOfStream) {
                        pipeline.requested = false;
                        pipeline.eos = true;
                        FlushPipeline(pipeline, true);
                        if (m_scrubActive) {
                            // Scrubbed to/past the end: complete the scrub
                            // instead of ending the session.
                            m_scrubActive = false;
                            m_paused = true;
                            if (m_scrubQueueComplete)
                                QueueSessionEventI8(
                                    m_queue.Get(),
                                    MESessionScrubSampleComplete,
                                    m_scrubTarget);
                        } else if (!m_scrubbing) {
                            ForEachChain(pipeline.root, [](Chain& chain) {
                                if (chain.streamSink)
                                    chain.streamSink->PlaceMarker(
                                        MFSTREAMSINK_MARKER_ENDOFSEGMENT,
                                        nullptr, nullptr);
                            });
                        }
                    }
                    event.Reset();
                    if (m_stopPump) break;
                }
            }
            if (allEos && !m_scrubbing) {
                bool hasPending = false;
                bool waitingForSegment = false;
                {
                    // Peek without blocking Stop (which joins this thread
                    // while holding m_lock): try-lock in a retry loop.
                    std::unique_lock<std::mutex> lock_(m_lock,
                                                       std::try_to_lock);
                    if (!lock_.owns_lock()) {
                        Sleep(1);
                        continue;
                    }
                    hasPending = !m_pending.empty();
                    waitingForSegment =
                        !hasPending && m_sequencer && m_hasSegment &&
                        !m_sequencer->IsLastSegment(m_segmentId);
                    if (hasPending) {
                        TransitionToNextLocked();
                        continue;
                    }
                }
                if (waitingForSegment) {
                    // Sequencer expects the application to queue the next
                    // segment (MENewPresentation); wait for SetTopology.
                    Sleep(5);
                    continue;
                }
                if (!m_ended) {
                    m_ended = true;
                    QueueSessionEventU32(m_queue.Get(),
                                         MESessionTopologyStatus,
                                         kTopoStatusEnded);
                    QueueSessionEvent(m_queue.Get(), MESessionEnded);
                }
                break;
            }
            if (!progress) Sleep(1);
        }
    }
    void StopPumpLocked() {
        m_stopPump = true;
        FlushAllSinks(m_pipelines);
        for (auto& queued : m_pending) FlushAllSinks(queued.pipelines);
        if (m_pumpThread.joinable()) m_pumpThread.join();
        m_stopPump = false;
    }
    void StartPumpLocked() {
        m_stopPump = false;
        if (m_pumpThread.joinable() && !m_pumpRunning)
            m_pumpThread.join();
        if (!m_pumpThread.joinable())
            m_pumpThread = std::thread([this] { PumpLoop(); });
    }
    std::vector<IMFMediaSource*> SourcesOf(
        const std::vector<std::shared_ptr<Pipeline>>& pipelines) {
        std::vector<IMFMediaSource*> sources;
        for (auto& pipeline : pipelines) {
            IMFMediaSource* source = pipeline->source.Get();
            if (source &&
                std::find(sources.begin(), sources.end(), source) ==
                    sources.end())
                sources.push_back(source);
        }
        return sources;
    }
    HRESULT BuildPresentationDescriptor(IMFMediaSource* source,
                                        IMFPresentationDescriptor** ppPd) {
        ComPtr<IMFPresentationDescriptor> pd;
        HRESULT hr = source->CreatePresentationDescriptor(pd.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            for (auto& pipeline : m_pipelines) {
                if (pipeline->source.Get() == source && pipeline->presentation) {
                    *ppPd = pipeline->presentation.Get();
                    (*ppPd)->AddRef();
                    return S_OK;
                }
            }
            return hr;
        }
        DWORD count = 0;
        pd->GetStreamDescriptorCount(&count);
        for (DWORD i = 0; i < count; i++) {
            BOOL selected = FALSE;
            ComPtr<IMFStreamDescriptor> sd;
            if (FAILED(pd->GetStreamDescriptorByIndex(
                    i, &selected, sd.ReleaseAndGetAddressOf())))
                continue;
            DWORD streamId = 0;
            sd->GetStreamIdentifier(&streamId);
            bool wanted = false;
            for (auto& pipeline : m_pipelines)
                if (pipeline->source.Get() == source &&
                    pipeline->streamId == streamId)
                    wanted = true;
            if (wanted) pd->SelectStream(i);
            else pd->DeselectStream(i);
        }
        *ppPd = pd.Detach();
        return S_OK;
    }
    void CollectStreams(IMFMediaSource* source) {
        for (int attempt = 0; attempt < 200; attempt++) {
            bool missing = false;
            for (auto& pipeline : m_pipelines)
                if (pipeline->source.Get() == source && !pipeline->stream)
                    missing = true;
            if (!missing) return;
            ComPtr<IMFMediaEvent> event;
            HRESULT hr = source->GetEvent(MF_EVENT_FLAG_NO_WAIT,
                                          event.ReleaseAndGetAddressOf());
            if (FAILED(hr)) { Sleep(2); continue; }
            MediaEventType type = MEUnknown;
            event->GetType(&type);
            if (type == MENewStream || type == MEUpdatedStream) {
                PROPVARIANT pv; PropVariantInit(&pv);
                if (SUCCEEDED(event->GetValue(&pv)) && pv.vt == VT_UNKNOWN &&
                    pv.punkVal) {
                    ComPtr<IMFMediaStream> stream;
                    if (SUCCEEDED(pv.punkVal->QueryInterface(
                            IID_IMFMediaStream,
                            (void**)stream.ReleaseAndGetAddressOf()))) {
                        ComPtr<IMFStreamDescriptor> sd;
                        DWORD streamId = 0;
                        if (SUCCEEDED(stream->GetStreamDescriptor(
                                sd.ReleaseAndGetAddressOf())) &&
                            SUCCEEDED(sd->GetStreamIdentifier(&streamId))) {
                            for (auto& pipeline : m_pipelines)
                                if (pipeline->source.Get() == source &&
                                    pipeline->streamId == streamId)
                                    pipeline->stream = stream;
                        }
                    }
                }
                PropVariantClear(&pv);
            }
        }
    }
    // Start all current sources at segment-local `localPosition`
    // (or each pipeline's MF_TOPONODE_MEDIASTART when localPosition < 0).
    HRESULT StartSourcesLocked(LONGLONG localPosition) {
        for (auto& sink : CollectSinks(m_pipelines))
            sink->SetPresentationClock(m_clock.Get());
        for (auto* source : SourcesOf(m_pipelines)) {
            ComPtr<IMFPresentationDescriptor> pd;
            HRESULT hr = BuildPresentationDescriptor(
                source, pd.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
            LONGLONG pos = localPosition;
            if (pos < 0) {
                pos = 0;
                for (auto& pipeline : m_pipelines)
                    if (pipeline->source.Get() == source) {
                        pos = pipeline->mediaStart;
                        break;
                    }
            }
            PROPVARIANT start; PropVariantInit(&start);
            start.vt = VT_I8; start.hVal.QuadPart = pos;
            hr = source->Start(pd.Get(), nullptr, &start);
            if (FAILED(hr)) return hr;
            CollectStreams(source);
        }
        for (auto& pipeline : m_pipelines)
            if (!pipeline->stream) return MF_E_INVALIDREQUEST;
        for (auto& pipeline : m_pipelines)
            ForEachChain(pipeline->root, [](Chain& chain) {
                for (auto& transform : chain.transforms)
                    transform->ProcessMessage(
                        MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
            });
        return S_OK;
    }
    void ResetPipelinesLocked() {
        for (auto& pipeline : m_pipelines) {
            pipeline->eos = false;
            pipeline->requested = false;
            pipeline->stream.Reset();
            pipeline->timeOffset = m_segmentOffset;
        }
        m_ended = false;
    }
    void AnnounceNextSegmentLocked() {
        if (!m_sequencer || !m_hasSegment) return;
        ComPtr<IMFPresentationDescriptor> nextPd;
        DWORD nextId = 0;
        if (FAILED(m_sequencer->NextSegment(
                m_segmentId, nextPd.ReleaseAndGetAddressOf(), &nextId)))
            return;
        if (nextId == m_newPresentationFor) return;
        for (auto& queued : m_pending)
            if (queued.hasSegment && queued.segmentId == nextId) return;
        m_newPresentationFor = nextId;
        PROPVARIANT pv; PropVariantInit(&pv);
        pv.vt = VT_UNKNOWN; pv.punkVal = nextPd.Get();
        QueueSessionEvent(m_queue.Get(), MENewPresentation, &pv);
    }
    // Segment transition at EOS (pump thread, m_lock held): continuous
    // clock, next segment offset by the previous segment's duration.
    void TransitionToNextLocked() {
        LONGLONG oldOffset = m_segmentOffset;
        LONGLONG oldDuration =
            (m_sequencer && m_hasSegment)
                ? m_sequencer->SegmentDuration(m_segmentId) : -1;
        MFTIME clockNow = 0;
        m_clock->GetTime(&clockNow);
        QueueSessionEventU32(m_queue.Get(), MESessionTopologyStatus,
                             kTopoStatusEnded);
        if (m_sequencer && m_hasSegment)
            m_sequencer->NotifySegmentEnded(m_segmentId);
        for (auto* source : SourcesOf(m_pipelines)) source->Stop();
        for (auto& pipeline : m_pipelines) FlushPipeline(*pipeline, false);

        QueuedTopology next = std::move(m_pending.front());
        m_pending.erase(m_pending.begin());
        m_fullTopology = next.full;
        m_pipelines = std::move(next.pipelines);
        m_sequencer = next.sequencer;
        m_segmentId = next.segmentId;
        m_hasSegment = next.hasSegment;
        m_segmentOffset = oldOffset + (oldDuration > 0
                                           ? oldDuration
                                           : std::max<LONGLONG>(
                                                 0, clockNow - oldOffset));
        m_segmentStartedOnce = true;
        ResetPipelinesLocked();
        HRESULT hr = StartSourcesLocked(-1);
        if (FAILED(hr)) {
            m_queue->QueueEventParams(MEError, GUID_NULL, hr, nullptr);
            m_stopPump = true;
            return;
        }
        if (m_sequencer && m_hasSegment)
            m_sequencer->NotifySegmentStarted(m_segmentId);
        QueueSessionEventU32(m_queue.Get(), MESessionTopologyStatus,
                             kTopoStatusStartedSource);
        QueueSessionEventI8(m_queue.Get(), MESessionNotifyPresentationTime,
                            m_segmentOffset);
        QueueSessionEventI8(m_queue.Get(), MESessionStarted, m_segmentOffset);
        AnnounceNextSegmentLocked();
    }
    // (Re)start playback at presentation position `pos`.
    HRESULT SeekRestartLocked(LONGLONG pos, bool queueStarted) {
        StopPumpLocked();
        for (auto& pipeline : m_pipelines) FlushPipeline(*pipeline, false);
        FlushAllSinks(m_pipelines);
        ResetPipelinesLocked();
        LONGLONG local = std::max<LONGLONG>(0, pos - m_segmentOffset);
        HRESULT hr = StartSourcesLocked(local);
        if (FAILED(hr)) return hr;
        m_clock->Start(pos);
        m_paused = false;
        m_scrubActive = false;
        m_sourceStale = false;
        m_state = State::Started;
        StartPumpLocked();
        if (queueStarted) {
            if (!m_segmentStartedOnce) {
                QueueSessionEventU32(m_queue.Get(),
                                     MESessionTopologyStatus,
                                     kTopoStatusStartedSource);
                QueueSessionEventI8(m_queue.Get(),
                                    MESessionNotifyPresentationTime,
                                    m_segmentOffset);
                if (m_sequencer && m_hasSegment)
                    m_sequencer->NotifySegmentStarted(m_segmentId);
                m_segmentStartedOnce = true;
            }
            QueueSessionEventI8(m_queue.Get(), MESessionStarted, pos);
            AnnounceNextSegmentLocked();
        }
        return S_OK;
    }
    // Scrub to presentation position `pos` and present one video frame.
    // Cache hits are presented directly; otherwise this is a keyframe
    // seek plus forward decode discarding frames before the target
    // (seek-back stepping -- there is no true reverse decode).
    HRESULT ScrubSeekLocked(LONGLONG pos, bool queueStarted,
                            bool queueComplete) {
        if (pos < m_segmentOffset) pos = m_segmentOffset;
        ComPtr<IMFSample> cached;
        LONGLONG cachedTime = 0;
        bool hasVideo = false;
        for (auto& pipeline : m_pipelines)
            if (pipeline->video) hasVideo = true;
        if (hasVideo && FindCachedFrame(pos, cached, cachedTime)) {
            StopPumpLocked();
            FlushAllSinks(m_pipelines);
            m_clock->SetRate(0.0f);
            m_clock->Start(pos);
            ComPtr<IMFSample> adjusted;
            if (SUCCEEDED(CloneSample(cached.Get(),
                                      adjusted.ReleaseAndGetAddressOf()))) {
                for (auto& pipeline : m_pipelines) {
                    if (!pipeline->video) continue;
                    adjusted->SetSampleTime(pos - pipeline->timeOffset);
                    ForEachChain(pipeline->root, [&](Chain& chain) {
                        if (chain.IsLeaf() &&
                            IsRendererSink(chain.sink.Get()))
                            LeafDeliver(chain, *pipeline, adjusted.Get());
                    });
                }
            }
            m_paused = true;
            m_scrubActive = false;
            m_sourceStale = true;
            m_state = State::Started;
            if (queueStarted)
                QueueSessionEventI8(m_queue.Get(), MESessionStarted, pos);
            if (queueComplete)
                QueueSessionEventI8(m_queue.Get(),
                                    MESessionScrubSampleComplete, pos);
            return S_OK;
        }
        StopPumpLocked();
        for (auto& pipeline : m_pipelines) FlushPipeline(*pipeline, false);
        FlushAllSinks(m_pipelines);
        ResetPipelinesLocked();
        LONGLONG local = std::max<LONGLONG>(0, pos - m_segmentOffset);
        HRESULT hr = StartSourcesLocked(local);
        if (FAILED(hr)) return hr;
        m_clock->SetRate(0.0f);
        m_clock->Start(pos);
        m_scrubTarget = pos;
        m_scrubQueueComplete = queueComplete;
        m_scrubPresented = false;
        m_scrubActive = true;
        m_paused = false;
        m_sourceStale = false;
        m_state = State::Started;
        StartPumpLocked();
        if (queueStarted)
            QueueSessionEventI8(m_queue.Get(), MESessionStarted, pos);
        return S_OK;
    }
    void ReverseLoop(ComPtr<IMFMediaSession> selfRef) {
        m_reverseRunning = true;
        LONGLONG frameDur = VideoFrameDuration();
        MFTIME now = 0;
        m_clock->GetTime(&now);
        LONGLONG pos = now;
        while (!m_reverseStop) {
            float rate = std::fabs(m_rate);
            if (rate < 0.25f) rate = 0.25f;
            DWORD intervalMs = (DWORD)std::max<LONGLONG>(
                1, frameDur / 10000 / (LONGLONG)std::ceil(rate));
            for (DWORD slept = 0; slept < intervalMs && !m_reverseStop;
                 slept += 5)
                Sleep(std::min<DWORD>(5, intervalMs - slept));
            if (m_reverseStop) break;
            pos -= frameDur;
            bool atStart = pos <= m_segmentOffset;
            if (atStart) pos = m_segmentOffset;
            {
                std::lock_guard<std::mutex> lock_(m_lock);
                if (m_reverseStop) break;
                if (m_state != State::Started) break;
                ScrubSeekLocked(pos, false, false);
            }
            if (atStart) break;
        }
        m_reverseRunning = false;
        (void)selfRef;
    }
    void StopReverse() {
        m_reverseStop = true;
        std::lock_guard<std::mutex> lock_(m_reverseMutex);
        if (m_reverseThread.joinable() &&
            m_reverseThread.get_id() != std::this_thread::get_id())
            m_reverseThread.join();
    }
    HRESULT StopInternalLocked(bool queueEvent) {
        StopPumpLocked();
        for (auto* source : SourcesOf(m_pipelines)) source->Stop();
        for (auto& queued : m_pending)
            for (auto* source : SourcesOf(queued.pipelines)) source->Stop();
        for (auto& pipeline : m_pipelines) FlushPipeline(*pipeline, false);
        FlushAllSinks(m_pipelines);
        for (auto& pipeline : m_pipelines) {
            pipeline->requested = false;
            pipeline->eos = false;
        }
        m_pending.clear();
        m_clock->Stop();
        m_paused = false;
        m_ended = false;
        m_scrubActive = false;
        m_segmentStartedOnce = false;
        if (m_state != State::Shutdown && m_state != State::Closed)
            m_state = State::Stopped;
        if (queueEvent) QueueSessionEvent(m_queue.Get(), MESessionStopped);
        return S_OK;
    }
public:
    explicit CMediaSession(IMFAttributes* configuration)
        : m_queue(new CEventQueue()), m_clock(new CPresentationClock()) {
        if (configuration) {
            m_configuration = ComPtr<IMFAttributes>(configuration);
            m_configuration->AddRef();
        }
        m_rateControl = ComPtr<CRateControl>(new CRateControl(this));
    }
    ~CMediaSession() {
        m_reverseStop = true;
        m_stopPump = true;
        FlushAllSinks(m_pipelines);
        if (m_pumpThread.joinable()) m_pumpThread.join();
        if (m_reverseThread.joinable() &&
            m_reverseThread.get_id() != std::this_thread::get_id())
            m_reverseThread.join();
        if (m_rateControl) m_rateControl->DetachSession();
    }
    SHIM_IUNKNOWN_DECL;
    void CurrentRate(BOOL* thin, float* rate) {
        std::lock_guard<std::mutex> lock_(m_lock);
        *thin = m_thin ? TRUE : FALSE;
        *rate = m_rate;
    }
    HRESULT ApplyRate(BOOL thin, float rate) {
        bool valid = rate == 0.0f ||
                     (rate >= 0.25f && rate <= 4.0f) ||
                     (rate <= -0.25f && rate >= -4.0f);
        if (!valid) return MF_E_UNSUPPORTED_RATE;
        if (rate >= 0.0f || m_reverseRunning) StopReverse();
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        bool wasScrubbing = m_scrubbing;
        m_thin = thin != FALSE;
        m_rate = rate;
        HRESULT hr = S_OK;
        if (rate == 0.0f) {
            // Scrubbing: freeze the clock; Start seeks present one frame.
            m_scrubbing = true;
            m_clock->SetRate(0.0f);
            if (m_state == State::Started) m_paused = true;
        } else if (rate < 0.0f) {
            // Reverse by seek-back frame stepping (cache + keyframe
            // seeks), not true reverse decode.
            m_scrubbing = true;
            m_clock->SetRate(0.0f);
            if (m_state == State::Started) {
                MFTIME now = 0;
                m_clock->GetTime(&now);
                m_clock->Start(now);
                m_reverseStop = false;
                ComPtr<IMFMediaSession> selfRef(
                    static_cast<IMFMediaSession*>(this));
                selfRef->AddRef();
                std::lock_guard<std::mutex> revLock(m_reverseMutex);
                if (m_reverseThread.joinable()) m_reverseThread.join();
                m_reverseThread = std::thread(
                    [this, selfRef] { ReverseLoop(selfRef); });
            }
        } else {
            m_scrubbing = false;
            m_clock->SetRate(rate);
            if (wasScrubbing && m_state == State::Started) {
                // Resume forward playback from the scrub position.
                MFTIME now = 0;
                m_clock->GetTime(&now);
                hr = SeekRestartLocked(now, true);
            }
        }
        if (SUCCEEDED(hr)) {
            PROPVARIANT pv; PropVariantInit(&pv);
            pv.vt = VT_R4; pv.fltVal = rate;
            QueueSessionEvent(m_queue.Get(), MESessionRateChanged, &pv);
        }
        return hr;
    }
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
    HRESULT STDMETHODCALLTYPE SetTopology(DWORD flags, IMFTopology* topology) override {
        if (!topology) return E_POINTER;
        // Resolve first so a bad topology leaves the current one intact.
        ComPtr<CTopology> full(new CTopology());
        HRESULT hr = full->CloneFrom(topology);
        if (FAILED(hr)) return hr;
        std::vector<std::shared_ptr<Pipeline>> pipelines;
        bool insertDecoders = !(flags & MFSESSION_SETTOPOLOGY_NORESOLUTION);
        hr = ResolveTopology(full.Get(), insertDecoders, pipelines);
        if (FAILED(hr)) {
            std::lock_guard<std::mutex> lock_(m_lock);
            m_queue->QueueEventParams(MESessionTopologySet, GUID_NULL, hr,
                                      nullptr);
            return hr;
        }
        QueuedTopology queued;
        queued.full = ComPtr<IMFTopology>(full.Get());
        queued.full->AddRef();
        queued.pipelines = std::move(pipelines);
        ComPtr<IUnknown> sequencerUnknown;
        if (SUCCEEDED(topology->GetUnknown(
                kAttrSequencerSource, IID_IUnknown,
                (void**)sequencerUnknown.ReleaseAndGetAddressOf())) &&
            sequencerUnknown)
            sequencerUnknown->QueryInterface(
                kIidSequencerInternal,
                (void**)queued.sequencer.ReleaseAndGetAddressOf());
        WORD nodeCount = 0;
        topology->GetNodeCount(&nodeCount);
        for (WORD i = 0; i < nodeCount && !queued.hasSegment; i++) {
            ComPtr<IMFTopologyNode> node;
            if (FAILED(topology->GetNode(i, node.ReleaseAndGetAddressOf())))
                continue;
            UINT32 elementId = 0;
            if (SUCCEEDED(node->GetUINT32(MF_TOPONODE_SEQUENCE_ELEMENTID,
                                          &elementId)) && elementId) {
                queued.segmentId = elementId;
                queued.hasSegment = true;
            }
        }
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        bool playing = m_state == State::Started || m_state == State::Paused;
        if (playing && !(flags & MFSESSION_SETTOPOLOGY_CLEAR_CURRENT) &&
            !m_pipelines.empty()) {
            // Queue for gapless-ish transition at end of the current
            // topology (sequencer segments; stock MF semantics).
            m_pending.push_back(std::move(queued));
            PROPVARIANT pv; PropVariantInit(&pv);
            pv.vt = VT_UNKNOWN; pv.punkVal = m_pending.back().full.Get();
            QueueSessionEvent(m_queue.Get(), MESessionTopologySet, &pv);
            QueueSessionEventU32(m_queue.Get(), MESessionTopologyStatus,
                                 kTopoStatusReady);
            return S_OK;
        }
        if (playing || (flags & MFSESSION_SETTOPOLOGY_CLEAR_CURRENT))
            StopInternalLocked(false);
        m_fullTopology = queued.full;
        m_pipelines = std::move(queued.pipelines);
        m_sequencer = queued.sequencer;
        m_segmentId = queued.segmentId;
        m_hasSegment = queued.hasSegment;
        m_newPresentationFor = 0;
        m_segmentOffset = 0;
        m_segmentStartedOnce = false;
        m_ended = false;
        ResetPipelinesLocked();
        if (m_state == State::Closed) m_state = State::Stopped;
        PROPVARIANT pv; PropVariantInit(&pv);
        pv.vt = VT_UNKNOWN; pv.punkVal = m_fullTopology.Get();
        QueueSessionEvent(m_queue.Get(), MESessionTopologySet, &pv);
        QueueSessionEventU32(m_queue.Get(), MESessionTopologyStatus,
                             kTopoStatusReady);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ClearTopologies() override {
        StopReverse();
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        StopInternalLocked(false);
        m_fullTopology.Reset();
        m_pipelines.clear();
        m_sequencer.Reset();
        m_hasSegment = false;
        QueueSessionEvent(m_queue.Get(), MESessionTopologiesCleared);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Start(const GUID* timeFormat,
                                    const PROPVARIANT* startPosition) override {
        if (timeFormat && !IsEqualGUID(*timeFormat, GUID_NULL))
            return MF_E_UNSUPPORTED_TIME_FORMAT;
        bool hasPosition = startPosition && startPosition->vt == VT_I8;
        LONGLONG position = hasPosition ? startPosition->hVal.QuadPart : 0;
        if (hasPosition && m_reverseRunning) {
            // Seek while reversing: stop stepping, scrub to the position,
            // then resume reverse from there if rate is still negative.
            StopReverse();
            float rate;
            {
                std::lock_guard<std::mutex> lock_(m_lock);
                rate = m_rate;
                if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
                if (m_pipelines.empty()) return MF_E_INVALIDREQUEST;
                HRESULT hr = ScrubSeekLocked(position, true, true);
                if (FAILED(hr)) return hr;
            }
            if (rate < 0.0f) return ApplyRate(m_thin ? TRUE : FALSE, rate);
            return S_OK;
        }
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        if (m_pipelines.empty()) return MF_E_INVALIDREQUEST;
        if (m_scrubbing && m_rate == 0.0f && hasPosition)
            return ScrubSeekLocked(position, true, true);
        if (m_state == State::Paused && !hasPosition) {
            // Resume.
            for (auto* source : SourcesOf(m_pipelines)) {
                ComPtr<IMFPresentationDescriptor> pd;
                HRESULT hr = BuildPresentationDescriptor(
                    source, pd.ReleaseAndGetAddressOf());
                if (FAILED(hr)) return hr;
                PROPVARIANT empty; PropVariantInit(&empty);
                hr = source->Start(pd.Get(), nullptr, &empty);
                if (FAILED(hr) && hr != MF_E_INVALID_STATE_TRANSITION)
                    return hr;
            }
            if (m_sourceStale || m_scrubbing) {
                MFTIME now = 0;
                m_clock->GetTime(&now);
                if (m_scrubbing) {
                    m_clock->Start(now); // frozen at scrub position
                    m_state = State::Started;
                    m_paused = true;
                    QueueSessionEventI8(m_queue.Get(), MESessionStarted, now);
                    return S_OK;
                }
                return SeekRestartLocked(now, true);
            }
            m_clock->Start(PRESENTATION_CURRENT_POSITION);
            m_paused = false;
            m_state = State::Started;
            StartPumpLocked();
            MFTIME now = 0;
            m_clock->GetTime(&now);
            QueueSessionEventI8(m_queue.Get(), MESessionStarted, now);
            return S_OK;
        }
        if (m_state == State::Started && !hasPosition && !m_ended &&
            !m_scrubbing) {
            MFTIME now = 0;
            m_clock->GetTime(&now);
            QueueSessionEventI8(m_queue.Get(), MESessionStarted, now);
            return S_OK; // already playing
        }
        LONGLONG pos = hasPosition
                           ? position
                           : m_segmentOffset +
                                 (m_pipelines.empty()
                                      ? 0
                                      : m_pipelines.front()->mediaStart);
        return SeekRestartLocked(pos, true);
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        StopReverse();
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        if (m_state != State::Started) return MF_E_INVALID_STATE_TRANSITION;
        m_paused = true;
        m_clock->Pause();
        for (auto* source : SourcesOf(m_pipelines)) source->Pause();
        m_state = State::Paused;
        QueueSessionEvent(m_queue.Get(), MESessionPaused);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        m_reverseStop = true;
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
            StopInternalLocked(true);
        }
        StopReverse();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close() override {
        m_reverseStop = true;
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
            StopInternalLocked(false);
            for (auto& sink : CollectSinks(m_pipelines)) sink->Shutdown();
            m_pipelines.clear();
            m_fullTopology.Reset();
            m_sequencer.Reset();
            m_hasSegment = false;
            m_state = State::Closed;
            QueueSessionEvent(m_queue.Get(), MESessionClosed);
        }
        StopReverse();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        m_reverseStop = true;
        {
            std::lock_guard<std::mutex> lock_(m_lock);
            if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
            StopInternalLocked(false);
            for (auto& sink : CollectSinks(m_pipelines)) sink->Shutdown();
            m_pipelines.clear();
            m_fullTopology.Reset();
            m_sequencer.Reset();
            m_hasSegment = false;
            m_state = State::Shutdown;
            m_queue->Shutdown();
        }
        StopReverse();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetClock(IMFClock** ppClock) override {
        if (!ppClock) return E_POINTER;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        *ppClock = static_cast<IMFClock*>(m_clock.Get());
        (*ppClock)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSessionCapabilities(DWORD* caps) override {
        if (!caps) return E_POINTER;
        *caps = MFSESSIONCAP_START | MFSESSIONCAP_SEEK | MFSESSIONCAP_PAUSE |
                MFSESSIONCAP_RATE_FORWARD | MFSESSIONCAP_RATE_REVERSE |
                MFSESSIONCAP_DOES_NOT_USE_NETWORK;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFullTopology(DWORD, TOPOID,
                                              IMFTopology** ppTopology) override {
        if (!ppTopology) return E_POINTER;
        *ppTopology = nullptr;
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        if (!m_fullTopology) return MF_E_NOT_FOUND;
        ComPtr<CTopology> clone(new CTopology());
        HRESULT hr = clone->CloneFrom(m_fullTopology.Get());
        if (FAILED(hr)) return hr;
        *ppTopology = clone.Detach();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetService(REFGUID service, REFIID riid,
                                         void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualGUID(service, MF_RATE_CONTROL_SERVICE))
            return m_rateControl->QueryInterface(riid, ppv);
        std::lock_guard<std::mutex> lock_(m_lock);
        for (auto& sink : CollectSinks(m_pipelines)) {
            ComPtr<IMFGetService> getService;
            if (FAILED(sink->QueryInterface(
                    IID_IMFGetService,
                    (void**)getService.ReleaseAndGetAddressOf())))
                continue;
            if (SUCCEEDED(getService->GetService(service, riid, ppv)) && *ppv)
                return S_OK;
        }
        return MF_E_UNSUPPORTED_SERVICE;
    }
};
HRESULT STDMETHODCALLTYPE CMediaSession::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
        IsEqualGUID(riid, IID_IMFMediaSession)) {
        *ppv = static_cast<IMFMediaSession*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IMFGetService)) {
        *ppv = static_cast<IMFGetService*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CMediaSession::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CMediaSession::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

HRESULT STDMETHODCALLTYPE CRateControl::SetRate(BOOL thin, float rate) {
    if (!m_session) return MF_E_SHUTDOWN;
    return m_session->ApplyRate(thin, rate);
}
HRESULT STDMETHODCALLTYPE CRateControl::GetRate(BOOL* thin, float* rate) {
    if (!thin || !rate) return E_POINTER;
    if (!m_session) return MF_E_SHUTDOWN;
    m_session->CurrentRate(thin, rate);
    return S_OK;
}

} // namespace

// ============================================================================
// Factories
// ============================================================================
HRESULT CreateMediaSession(IMFAttributes* configuration,
                           IMFMediaSession** ppSession) {
    if (!ppSession) return E_POINTER;
    *ppSession = new CMediaSession(configuration);
    return S_OK;
}
HRESULT CreateSequencerSource(IUnknown* /*reserved*/,
                              IMFSequencerSource** ppSequencer) {
    if (!ppSequencer) return E_POINTER;
    *ppSequencer = new CSequencerSource();
    return S_OK;
}
HRESULT CreateTopology(IMFTopology** ppTopology) {
    if (!ppTopology) return E_POINTER;
    *ppTopology = new CTopology();
    return S_OK;
}
HRESULT CreateTopologyNode(MF_TOPOLOGY_TYPE nodeType, IMFTopologyNode** ppNode) {
    if (!ppNode) return E_POINTER;
    *ppNode = nullptr;
    if (nodeType != MF_TOPOLOGY_OUTPUT_NODE &&
        nodeType != MF_TOPOLOGY_SOURCESTREAM_NODE &&
        nodeType != MF_TOPOLOGY_TRANSFORM_NODE &&
        nodeType != MF_TOPOLOGY_TEE_NODE)
        return E_INVALIDARG;
    *ppNode = new CTopologyNode(nodeType);
    return S_OK;
}
HRESULT CreateTopoLoader(IMFTopoLoader** ppLoader) {
    if (!ppLoader) return E_POINTER;
    *ppLoader = new CTopoLoader();
    return S_OK;
}
HRESULT CreatePresentationClock(IMFPresentationClock** ppClock) {
    if (!ppClock) return E_POINTER;
    *ppClock = new CPresentationClock();
    return S_OK;
}
HRESULT CreateSystemTimeSource(IMFPresentationTimeSource** ppSource) {
    if (!ppSource) return E_POINTER;
    *ppSource = new CSystemTimeSource();
    return S_OK;
}
HRESULT CreateInternalDecoderMft(bool video, IMFTransform** ppTransform) {
    if (!ppTransform) return E_POINTER;
    *ppTransform = new CInternalDecoderMft(video);
    return S_OK;
}
HRESULT GetService(IUnknown* object, REFGUID service, REFIID riid, void** ppv) {
    if (!object || !ppv) return E_POINTER;
    *ppv = nullptr;
    ComPtr<IMFGetService> getService;
    HRESULT hr = object->QueryInterface(
        IID_IMFGetService, (void**)getService.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return MF_E_UNSUPPORTED_SERVICE;
    return getService->GetService(service, riid, ppv);
}
HRESULT GetTopoNodeCurrentType(IMFTopologyNode* node, DWORD streamIndex,
                               BOOL output, IMFMediaType** ppType) {
    if (!node || !ppType) return E_POINTER;
    *ppType = nullptr;
    MF_TOPOLOGY_TYPE type = MF_TOPOLOGY_MAX;
    node->GetNodeType(&type);
    ComPtr<IUnknown> object;
    node->GetObject(object.ReleaseAndGetAddressOf());
    if (type == MF_TOPOLOGY_TRANSFORM_NODE && object) {
        ComPtr<IMFTransform> transform;
        if (SUCCEEDED(object->QueryInterface(
                IID_IMFTransform, (void**)transform.ReleaseAndGetAddressOf()))) {
            return output ? transform->GetOutputCurrentType(streamIndex, ppType)
                          : transform->GetInputCurrentType(streamIndex, ppType);
        }
    }
    if (type == MF_TOPOLOGY_SOURCESTREAM_NODE) {
        ComPtr<IUnknown> sdUnknown;
        if (SUCCEEDED(node->GetUnknown(
                MF_TOPONODE_STREAM_DESCRIPTOR, IID_IUnknown,
                (void**)sdUnknown.ReleaseAndGetAddressOf())) && sdUnknown) {
            ComPtr<IMFStreamDescriptor> sd;
            if (SUCCEEDED(sdUnknown->QueryInterface(
                    IID_IMFStreamDescriptor, (void**)sd.ReleaseAndGetAddressOf()))) {
                ComPtr<IMFMediaTypeHandler> handler;
                if (SUCCEEDED(sd->GetMediaTypeHandler(
                        handler.ReleaseAndGetAddressOf()))) {
                    if (SUCCEEDED(handler->GetCurrentMediaType(ppType)))
                        return S_OK;
                    return handler->GetMediaTypeByIndex(0, ppType);
                }
            }
        }
    }
    if (type == MF_TOPOLOGY_TEE_NODE) {
        // A tee passes its input type through to every output.
        ComPtr<IMFTopologyNode> upstream;
        DWORD outputIndex = 0;
        if (SUCCEEDED(node->GetInput(0, upstream.ReleaseAndGetAddressOf(),
                                     &outputIndex)))
            return GetTopoNodeCurrentType(upstream.Get(), outputIndex, TRUE,
                                          ppType);
        return MF_E_NOT_FOUND;
    }
    if (type == MF_TOPOLOGY_OUTPUT_NODE && object) {
        ComPtr<IMFMediaSink> sink;
        if (SUCCEEDED(object->QueryInterface(
                IID_IMFMediaSink, (void**)sink.ReleaseAndGetAddressOf()))) {
            ComPtr<IMFStreamSink> streamSink;
            if (SUCCEEDED(sink->GetStreamSinkByIndex(
                    streamIndex, streamSink.ReleaseAndGetAddressOf()))) {
                ComPtr<IMFMediaTypeHandler> handler;
                if (SUCCEEDED(streamSink->GetMediaTypeHandler(
                        handler.ReleaseAndGetAddressOf())))
                    return handler->GetCurrentMediaType(ppType);
            }
        }
    }
    return MF_E_NOT_FOUND;
}

} // namespace shim
