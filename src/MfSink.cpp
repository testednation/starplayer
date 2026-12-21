#include "MfSink.h"
#include "MfEventCompat.h"
using star_mf_compat::StarCreateMediaEvent;
using star_mf_compat::StarCreateAsyncResult;
#include <cstring>
#include <condition_variable>
#include <deque>
extern "C" {
#include <libavutil/audio_fifo.h>
#include <libavutil/frame.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
}

// IMFActivate / sink attribute GUIDs (StarPlayer family, xx=0x5D..0x5F;
// 0x50-0x5C are the hardware MFT / sink CLSIDs).
const GUID STAR_MF_SINK_OUTPUT_URL =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x5d} };
const GUID STAR_MF_SINK_CONTAINER =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x5e} };
const GUID STAR_MF_SINK_OUTPUT_BYTE_STREAM =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x5f} };

namespace {

constexpr int64_t kHnsPerSecond = 10000000LL;

#define STAR_SINK_FOURCC_GUID(a,b,c,d) \
    { (DWORD)((BYTE)(a) | ((BYTE)(b) << 8) | ((BYTE)(c) << 16) | ((BYTE)(d) << 24)), \
      0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} }
#define STAR_SINK_WAVETAG_GUID(tag) \
    { (DWORD)(tag), 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} }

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
std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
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
void RegisterComClass(REFCLSID clsid, const wchar_t* name, const wchar_t* dllPath) {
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

// ============================================================================
// Containers
// ============================================================================
struct SinkContainer {
    const wchar_t* key;       // "mkv" ...
    const wchar_t* name;      // friendly / registry name
    const GUID* clsid;
    const char* muxer;        // av_guess_format name
    const char* extension;    // for URL-extension resolution
};
const SinkContainer kContainers[] = {
    { L"mkv",  L"StarPlayer Matroska Media Sink", &CLSID_StarPlayerSinkMkv,  "matroska", "mkv" },
    { L"webm", L"StarPlayer WebM Media Sink",     &CLSID_StarPlayerSinkWebm, "webm",     "webm" },
    { L"mp4",  L"StarPlayer MP4 Media Sink",      &CLSID_StarPlayerSinkMp4,  "mp4",      "mp4" },
    { L"mov",  L"StarPlayer QuickTime Media Sink",&CLSID_StarPlayerSinkMov,  "mov",      "mov" },
    { L"avi",  L"StarPlayer AVI Media Sink",      &CLSID_StarPlayerSinkAvi,  "avi",      "avi" },
    { L"ogg",  L"StarPlayer Ogg Media Sink",      &CLSID_StarPlayerSinkOgg,  "ogg",      "ogg" },
    { L"asf",  L"StarPlayer ASF Media Sink",      &CLSID_StarPlayerSinkAsf,  "asf",      "asf" },
};
const SinkContainer* ContainerByKey(const std::wstring& keyIn) {
    std::wstring key = Lower(keyIn);
    if (key == L"matroska") key = L"mkv";
    if (key == L"wmv" || key == L"wma") key = L"asf";
    if (key == L"m4v") key = L"mp4";
    for (const auto& c : kContainers)
        if (key == c.key) return &c;
    return nullptr;
}
const SinkContainer* ContainerByClsid(REFCLSID clsid) {
    for (const auto& c : kContainers)
        if (IsEqualGUID(clsid, *c.clsid)) return &c;
    return nullptr;
}
const SinkContainer* ContainerByUrl(const std::wstring& url) {
    size_t dot = url.find_last_of(L'.');
    size_t slash = url.find_last_of(L"\\/");
    if (dot == std::wstring::npos ||
        (slash != std::wstring::npos && dot < slash))
        return nullptr;
    return ContainerByKey(url.substr(dot + 1));
}

// ============================================================================
// Subtype mapping
// ============================================================================
bool IsRawSubtype(const GUID& subtype) {
    return subtype == MFVideoFormat_NV12 || subtype == MFVideoFormat_RGB32 ||
           subtype == MFAudioFormat_PCM || subtype == MFAudioFormat_Float;
}

// Compressed subtype -> codec. Returns AV_CODEC_ID_NONE when unknown/raw.
AVCodecID CodecIdForSubtype(const GUID& s, bool* isVideo) {
    struct Entry { GUID subtype; AVCodecID codec; bool video; };
    static const Entry kEntries[] = {
        { STAR_SINK_FOURCC_GUID('H','2','6','4'), AV_CODEC_ID_H264, true },
        { STAR_SINK_FOURCC_GUID('A','V','C','1'), AV_CODEC_ID_H264, true },
        { STAR_SINK_FOURCC_GUID('H','E','V','C'), AV_CODEC_ID_HEVC, true },
        { STAR_SINK_FOURCC_GUID('H','V','C','1'), AV_CODEC_ID_HEVC, true },
        { STAR_SINK_FOURCC_GUID('H','E','V','1'), AV_CODEC_ID_HEVC, true },
        { STAR_SINK_FOURCC_GUID('A','V','0','1'), AV_CODEC_ID_AV1, true },
        { STAR_SINK_FOURCC_GUID('V','P','9','0'), AV_CODEC_ID_VP9, true },
        { STAR_SINK_FOURCC_GUID('V','P','8','0'), AV_CODEC_ID_VP8, true },
        { STAR_SINK_FOURCC_GUID('M','P','4','V'), AV_CODEC_ID_MPEG4, true },
        { STAR_SINK_FOURCC_GUID('M','4','S','2'), AV_CODEC_ID_MPEG4, true },
        { STAR_SINK_FOURCC_GUID('X','V','I','D'), AV_CODEC_ID_MPEG4, true },
        { STAR_SINK_FOURCC_GUID('M','J','P','G'), AV_CODEC_ID_MJPEG, true },
        { STAR_SINK_FOURCC_GUID('W','M','V','3'), AV_CODEC_ID_WMV3, true },
        { STAR_SINK_FOURCC_GUID('W','V','C','1'), AV_CODEC_ID_VC1, true },
        { STAR_SINK_FOURCC_GUID('T','H','E','O'), AV_CODEC_ID_THEORA, true },
        { STAR_SINK_WAVETAG_GUID(0x1610), AV_CODEC_ID_AAC, false },
        { STAR_SINK_WAVETAG_GUID(0x00FF), AV_CODEC_ID_AAC, false },
        { STAR_SINK_WAVETAG_GUID(0x0055), AV_CODEC_ID_MP3, false },
        { STAR_SINK_WAVETAG_GUID(0x704F), AV_CODEC_ID_OPUS, false },
        { STAR_SINK_WAVETAG_GUID(0xF1AC), AV_CODEC_ID_FLAC, false },
        { STAR_SINK_WAVETAG_GUID(0x6C61), AV_CODEC_ID_ALAC, false },
        { STAR_SINK_WAVETAG_GUID(0x2000), AV_CODEC_ID_AC3, false },
        { STAR_SINK_WAVETAG_GUID(0x2001), AV_CODEC_ID_DTS, false },
        { STAR_SINK_WAVETAG_GUID(0x0161), AV_CODEC_ID_WMAV2, false },
        { STAR_SINK_WAVETAG_GUID(0x0162), AV_CODEC_ID_WMAPRO, false },
        { { 0x8d2fd10b, 0x5841, 0x4a6b, {0x89,0x05,0x58,0x8f,0xec,0x1a,0xde,0xd9} },
          AV_CODEC_ID_VORBIS, false },
    };
    for (const auto& e : kEntries) {
        if (s == e.subtype) {
            if (isVideo) *isVideo = e.video;
            return e.codec;
        }
    }
    if (s == MFVideoFormat_MPEG2) { if (isVideo) *isVideo = true; return AV_CODEC_ID_MPEG2VIDEO; }
    if (s == MFVideoFormat_MP4V || s == MFVideoFormat_M4S2) {
        if (isVideo) *isVideo = true; return AV_CODEC_ID_MPEG4;
    }
    if (s == MFAudioFormat_Dolby_AC3) { if (isVideo) *isVideo = false; return AV_CODEC_ID_AC3; }
    if (s == MFAudioFormat_Dolby_DDPlus) { if (isVideo) *isVideo = false; return AV_CODEC_ID_EAC3; }
    return AV_CODEC_ID_NONE;
}

bool IsRefusedEncoderName(const char* name) {
    if (!name) return true;
    size_t len = strlen(name);
    return len > 3 && strcmp(name + len - 3, "_mf") == 0;
}

// Encoder for raw input, by container. Candidates in preference order;
// *_mf never used. Returns nullptr when this FFmpeg build has none.
const AVCodec* FindSinkEncoder(const SinkContainer* container, bool video,
                               AVCodecID* outCodecId) {
    struct Candidate { AVCodecID codec; const char* names[3]; };
    static const Candidate kWebmVideo[] = {
        { AV_CODEC_ID_VP9, { "libvpx-vp9", nullptr, nullptr } },
        { AV_CODEC_ID_VP8, { "libvpx", nullptr, nullptr } },
    };
    static const Candidate kOggVideo[] = {
        { AV_CODEC_ID_THEORA, { "libtheora", "theora", nullptr } },
    };
    static const Candidate kAsfVideo[] = {
        { AV_CODEC_ID_WMV3, { "wmv3", nullptr, nullptr } },
        { AV_CODEC_ID_MPEG4, { "mpeg4", nullptr, nullptr } },
    };
    static const Candidate kDefaultVideo[] = {
        { AV_CODEC_ID_H264, { "libx264", "libopenh264", nullptr } },
        { AV_CODEC_ID_MPEG4, { "mpeg4", nullptr, nullptr } },
    };
    static const Candidate kWebmOggAudio[] = {
        { AV_CODEC_ID_OPUS, { "libopus", "opus", nullptr } },
        { AV_CODEC_ID_VORBIS, { "libvorbis", "vorbis", nullptr } },
    };
    static const Candidate kAsfAudio[] = {
        { AV_CODEC_ID_WMAV2, { "wmav2", nullptr, nullptr } },
        { AV_CODEC_ID_AAC, { "aac", nullptr, nullptr } },
    };
    static const Candidate kDefaultAudio[] = {
        { AV_CODEC_ID_AAC, { "aac", nullptr, nullptr } },
        { AV_CODEC_ID_MP3, { "libmp3lame", nullptr, nullptr } },
        { AV_CODEC_ID_FLAC, { "flac", nullptr, nullptr } },
    };
    const Candidate* table = nullptr;
    size_t count = 0;
    std::wstring key = container ? container->key : L"mkv";
    if (video) {
        if (key == L"webm") { table = kWebmVideo; count = _countof(kWebmVideo); }
        else if (key == L"ogg") { table = kOggVideo; count = _countof(kOggVideo); }
        else if (key == L"asf") { table = kAsfVideo; count = _countof(kAsfVideo); }
        else { table = kDefaultVideo; count = _countof(kDefaultVideo); }
    } else {
        if (key == L"webm" || key == L"ogg") { table = kWebmOggAudio; count = _countof(kWebmOggAudio); }
        else if (key == L"asf") { table = kAsfAudio; count = _countof(kAsfAudio); }
        else { table = kDefaultAudio; count = _countof(kDefaultAudio); }
    }
    for (size_t i = 0; i < count; i++) {
        for (const char* name : table[i].names) {
            if (!name || IsRefusedEncoderName(name)) continue;
            const AVCodec* codec = avcodec_find_encoder_by_name(name);
            if (codec && !IsRefusedEncoderName(codec->name)) {
                if (outCodecId) *outCodecId = table[i].codec;
                return codec;
            }
        }
    }
    if (outCodecId) *outCodecId = AV_CODEC_ID_NONE;
    return nullptr;
}

// ============================================================================
// Event queue (same design as MftHardware.cpp; duplicated so the sink does
// not depend on the hardware MFT module)
// ============================================================================
class CStarSinkEventQueue : public IMFMediaEventQueue {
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
    CStarSinkEventQueue() { DllAddRef(); }
    ~CStarSinkEventQueue() { DllRelease(); }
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

// IMFAttributes forwarding to an MFCreateAttributes store. The including
// class provides ComPtr<IMFAttributes> m_attrs and its own IUnknown.
#define STAR_ATTRIBUTES_FORWARD() \
    IFACEMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { return m_attrs ? m_attrs->GetItem(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return m_attrs ? m_attrs->GetItemType(k, t) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override { return m_attrs ? m_attrs->CompareItem(k, v, r) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE t, BOOL* r) override { return m_attrs ? m_attrs->Compare(o, t, r) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { return m_attrs ? m_attrs->GetUINT32(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { return m_attrs ? m_attrs->GetUINT64(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetDouble(REFGUID k, double* v) override { return m_attrs ? m_attrs->GetDouble(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetGUID(REFGUID k, GUID* v) override { return m_attrs ? m_attrs->GetGUID(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetStringLength(REFGUID k, UINT32* v) override { return m_attrs ? m_attrs->GetStringLength(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetString(REFGUID k, LPWSTR s, UINT32 c, UINT32* l) override { return m_attrs ? m_attrs->GetString(k, s, c, l) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* s, UINT32* l) override { return m_attrs ? m_attrs->GetAllocatedString(k, s, l) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetBlobSize(REFGUID k, UINT32* v) override { return m_attrs ? m_attrs->GetBlobSize(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 c, UINT32* l) override { return m_attrs ? m_attrs->GetBlob(k, b, c, l) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* l) override { return m_attrs ? m_attrs->GetAllocatedBlob(k, b, l) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetUnknown(REFGUID k, REFIID riid, void** ppv) override { return m_attrs ? m_attrs->GetUnknown(k, riid, ppv) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return m_attrs ? m_attrs->SetItem(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP DeleteItem(REFGUID k) override { return m_attrs ? m_attrs->DeleteItem(k) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP DeleteAllItems() override { return m_attrs ? m_attrs->DeleteAllItems() : E_OUTOFMEMORY; } \
    IFACEMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return m_attrs ? m_attrs->SetUINT32(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return m_attrs ? m_attrs->SetUINT64(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP SetDouble(REFGUID k, double v) override { return m_attrs ? m_attrs->SetDouble(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return m_attrs ? m_attrs->SetGUID(k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 c) override { return m_attrs ? m_attrs->SetBlob(k, b, c) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP LockStore() override { return m_attrs ? m_attrs->LockStore() : E_OUTOFMEMORY; } \
    IFACEMETHODIMP UnlockStore() override { return m_attrs ? m_attrs->UnlockStore() : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetCount(UINT32* v) override { return m_attrs ? m_attrs->GetCount(v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return m_attrs ? m_attrs->GetItemByIndex(i, k, v) : E_OUTOFMEMORY; } \
    IFACEMETHODIMP CopyAllItems(IMFAttributes* d) override { return m_attrs ? m_attrs->CopyAllItems(d) : E_OUTOFMEMORY; }

// ============================================================================
// Shared sink core (sink + stream sinks hold it by shared_ptr)
// ============================================================================
struct SinkStreamCore {
    DWORD id = 0;
    ComPtr<IMFMediaType> type;
    bool video = false;
    bool encode = false;          // raw input -> encode; else stream-copy
    AVCodecID codecId = AV_CODEC_ID_NONE;
    AVStream* avStream = nullptr;
    AVCodecContext* enc = nullptr;
    SwsContext* sws = nullptr;
    SwrContext* swr = nullptr;
    AVAudioFifo* audioFifo = nullptr;
    int64_t nextPts = 0;          // encoder timebase units
    int64_t lastDts100ns = INT64_MIN;
    int64_t lastDuration100ns = 0;
    uint64_t samplesWritten = 0;
    ComPtr<CStarSinkEventQueue> events;
    bool removed = false;
    SinkStreamCore() : events(new CStarSinkEventQueue()) {}
    ~SinkStreamCore() {
        if (sws) sws_freeContext(sws);
        if (swr) swr_free(&swr);
        if (audioFifo) av_audio_fifo_free(audioFifo);
        if (enc) avcodec_free_context(&enc);
    }
};

struct SinkCore {
    std::mutex lock;
    const SinkContainer* preset = nullptr; // from CLSID, may be null
    std::wstring url;
    std::wstring containerKey;
    ComPtr<IMFByteStream> byteStream;
    AVFormatContext* fmt = nullptr;
    AVIOContext* avio = nullptr;
    uint8_t* avioBuffer = nullptr;
    std::vector<std::shared_ptr<SinkStreamCore>> streams;
    bool headerWritten = false;
    bool finalized = false;
    bool shutdown = false;
    HRESULT finalizeHr = S_OK;
    ComPtr<IMFPresentationClock> clock;

    ~SinkCore() {
        if (fmt) {
            if (avio) fmt->pb = nullptr;
            else if (fmt->pb && fmt->oformat &&
                     !(fmt->oformat->flags & AVFMT_NOFILE))
                avio_closep(&fmt->pb);
            avformat_free_context(fmt);
        }
        if (avio) avio_context_free(&avio);
    }
    const SinkContainer* ResolveContainer() const {
        if (!containerKey.empty()) {
            if (const SinkContainer* c = ContainerByKey(containerKey)) return c;
        }
        if (preset) return preset;
        if (const SinkContainer* c = ContainerByUrl(url)) return c;
        return ContainerByKey(L"mkv");
    }
};

int AvioWrite(void* opaque, const uint8_t* buf, int bufSize) {
    auto* stream = (IMFByteStream*)opaque;
    ULONG written = 0;
    HRESULT hr = stream->Write(buf, (ULONG)bufSize, &written);
    if (FAILED(hr) || written == 0) return AVERROR(EIO);
    return (int)written;
}
int64_t AvioSeek(void* opaque, int64_t offset, int whence) {
    auto* stream = (IMFByteStream*)opaque;
    if (whence == AVSEEK_SIZE) {
        QWORD length = 0;
        if (FAILED(stream->GetLength(&length))) return AVERROR(EIO);
        return (int64_t)length;
    }
    MFBYTESTREAM_SEEK_ORIGIN origin = msoBegin;
    if (whence == SEEK_CUR) origin = msoCurrent;
    else if (whence == SEEK_END) {
        QWORD length = 0;
        if (FAILED(stream->GetLength(&length))) return AVERROR(EIO);
        offset += (int64_t)length;
        origin = msoBegin;
    }
    QWORD position = 0;
    if (FAILED(stream->Seek(origin, offset, 0, &position))) return AVERROR(EIO);
    return (int64_t)position;
}

HRESULT CloneType(IMFMediaType* type, ComPtr<IMFMediaType>& out) {
    ComPtr<IMFMediaType> clone;
    HRESULT hr = MFCreateMediaType(&clone);
    if (FAILED(hr)) return hr;
    hr = type->CopyAllItems(clone.Get());
    if (FAILED(hr)) return hr;
    out = clone;
    return S_OK;
}

// Validate a stream media type against the (possibly unresolved) container
// and record encode/copy + codec on the stream core. Core lock held.
HRESULT ConfigureStreamLocked(SinkCore& core, SinkStreamCore& st,
                              IMFMediaType* type) {
    GUID major = GUID_NULL, subtype = GUID_NULL;
    if (FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major)) ||
        FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)))
        return MF_E_INVALIDMEDIATYPE;
    st.video = (major == MFMediaType_Video);
    if (!st.video && major != MFMediaType_Audio) return MF_E_INVALIDMEDIATYPE;
    if (IsRawSubtype(subtype)) {
        st.encode = true;
        const AVCodec* encoder =
            FindSinkEncoder(core.ResolveContainer(), st.video, &st.codecId);
        if (!encoder) return MF_E_INVALIDMEDIATYPE;
    } else {
        bool isVideo = false;
        st.codecId = CodecIdForSubtype(subtype, &isVideo);
        if (st.codecId == AV_CODEC_ID_NONE || isVideo != st.video)
            return MF_E_INVALIDMEDIATYPE;
        st.encode = false;
    }
    return CloneType(type, st.type);
}

// Open the muxer and write the header. Core lock held.
HRESULT OpenOutputLocked(SinkCore& core) {
    if (core.headerWritten) return S_OK;
    if (core.streams.empty()) return MF_E_SINK_NO_STREAMS;
    const SinkContainer* container = core.ResolveContainer();
    std::string path = WideToUtf8(core.url);
    if (path.rfind("file:///", 0) == 0) path = path.substr(8);
    else if (path.rfind("file://", 0) == 0) path = path.substr(7);
    if (!core.byteStream && path.empty()) return MF_E_INVALIDREQUEST;

    const AVOutputFormat* format = av_guess_format(container->muxer, nullptr, nullptr);
    if (!format) return MF_E_INVALIDMEDIATYPE; // muxer not in this FFmpeg build
    if (avformat_alloc_output_context2(&core.fmt, format, nullptr,
                                       path.empty() ? nullptr : path.c_str()) < 0)
        return E_OUTOFMEMORY;

    for (auto& stPtr : core.streams) {
        SinkStreamCore& st = *stPtr;
        if (st.removed) continue;
        // Re-resolve encode codec now that the container is final.
        GUID subtype = GUID_NULL;
        st.type->GetGUID(MF_MT_SUBTYPE, &subtype);
        if (st.encode) {
            if (!FindSinkEncoder(container, st.video, &st.codecId))
                return MF_E_INVALIDMEDIATYPE;
        }
        st.avStream = avformat_new_stream(core.fmt, nullptr);
        if (!st.avStream) return E_OUTOFMEMORY;
        AVCodecParameters* par = st.avStream->codecpar;
        par->codec_type = st.video ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO;
        par->codec_id = st.codecId;
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(st.type.Get(), MF_MT_FRAME_SIZE, &w, &h))) {
            par->width = (int)w;
            par->height = (int)h;
        }
        UINT32 v = 0;
        if (SUCCEEDED(st.type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)))
            par->sample_rate = (int)v;
        if (SUCCEEDED(st.type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
            av_channel_layout_default(&par->ch_layout, (int)v);
        if (SUCCEEDED(st.type->GetUINT32(MF_MT_AVG_BITRATE, &v)) && v > 0)
            par->bit_rate = v;

        if (!st.encode) {
            UINT32 extraSize = 0;
            const GUID* extraKeys[] = { &MF_MT_MPEG_SEQUENCE_HEADER, &MF_MT_USER_DATA };
            for (const GUID* k : extraKeys) {
                if (SUCCEEDED(st.type->GetBlobSize(*k, &extraSize)) && extraSize > 0) {
                    par->extradata =
                        (uint8_t*)av_mallocz(extraSize + AV_INPUT_BUFFER_PADDING_SIZE);
                    if (par->extradata &&
                        SUCCEEDED(st.type->GetBlob(*k, par->extradata, extraSize,
                                                   &extraSize)))
                        par->extradata_size = (int)extraSize;
                    break;
                }
            }
            st.avStream->time_base = AVRational{1, (int)kHnsPerSecond};
            continue;
        }

        const AVCodec* encoder = FindSinkEncoder(container, st.video, nullptr);
        if (!encoder) return MF_E_INVALIDMEDIATYPE;
        st.enc = avcodec_alloc_context3(encoder);
        if (!st.enc) return E_OUTOFMEMORY;
        if (st.video) {
            st.enc->width = par->width;
            st.enc->height = par->height;
            if (st.enc->width <= 0 || st.enc->height <= 0)
                return MF_E_INVALIDMEDIATYPE;
            UINT32 fn = 30, fd = 1;
            MFGetAttributeRatio(st.type.Get(), MF_MT_FRAME_RATE, &fn, &fd);
            if (fn == 0 || fd == 0) { fn = 30; fd = 1; }
            st.enc->time_base = AVRational{(int)fd, (int)fn};
            st.enc->framerate = AVRational{(int)fn, (int)fd};
            st.enc->pix_fmt = AV_PIX_FMT_YUV420P;
            const void* configs = nullptr;
            if (avcodec_get_supported_config(st.enc, encoder,
                                             AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                             &configs, nullptr) >= 0 && configs) {
                const AVPixelFormat* fmts = (const AVPixelFormat*)configs;
                st.enc->pix_fmt = fmts[0];
                for (int i = 0; fmts[i] != AV_PIX_FMT_NONE; i++)
                    if (fmts[i] == AV_PIX_FMT_YUV420P)
                        st.enc->pix_fmt = AV_PIX_FMT_YUV420P;
            }
            st.enc->bit_rate = par->bit_rate > 0 ? par->bit_rate : 4000000;
            st.enc->gop_size = 250;
            UINT32 keySpacing = 0;
            if (SUCCEEDED(st.type->GetUINT32(MF_MT_MAX_KEYFRAME_SPACING,
                                             &keySpacing)) && keySpacing > 0)
                st.enc->gop_size = (int)keySpacing;
            if (core.fmt->oformat->flags & AVFMT_GLOBALHEADER)
                st.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            av_opt_set(st.enc->priv_data, "preset", "veryfast", 0); // x264/x265
            av_opt_set(st.enc->priv_data, "deadline", "realtime", 0); // vpx
            av_opt_set(st.enc->priv_data, "cpu-used", "8", 0);        // vpx
        } else {
            st.enc->sample_rate = par->sample_rate > 0 ? par->sample_rate : 44100;
            int channels = par->ch_layout.nb_channels > 0 ? par->ch_layout.nb_channels : 2;
            av_channel_layout_default(&st.enc->ch_layout, channels);
            st.enc->time_base = AVRational{1, st.enc->sample_rate};
            st.enc->sample_fmt = AV_SAMPLE_FMT_FLTP;
            const void* configs = nullptr;
            if (avcodec_get_supported_config(st.enc, encoder,
                                             AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                                             &configs, nullptr) >= 0 && configs)
                st.enc->sample_fmt = ((const AVSampleFormat*)configs)[0];
            const int* rates = nullptr;
            if (avcodec_get_supported_config(st.enc, encoder,
                                             AV_CODEC_CONFIG_SAMPLE_RATE, 0,
                                             (const void**)&rates, nullptr) >= 0 &&
                rates) {
                int best = 0;
                for (int i = 0; rates[i] != 0; i++) {
                    if (rates[i] == st.enc->sample_rate) { best = rates[i]; break; }
                    if (!best || abs(rates[i] - st.enc->sample_rate) <
                                     abs(best - st.enc->sample_rate))
                        best = rates[i];
                }
                if (best) {
                    st.enc->sample_rate = best;
                    st.enc->time_base = AVRational{1, best};
                }
            }
            st.enc->bit_rate = par->bit_rate > 0 ? par->bit_rate : 128000;
            if (core.fmt->oformat->flags & AVFMT_GLOBALHEADER)
                st.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        if (avcodec_open2(st.enc, encoder, nullptr) < 0)
            return MF_E_INVALIDMEDIATYPE;
        if (avcodec_parameters_from_context(par, st.enc) < 0)
            return MF_E_INVALIDREQUEST;
        st.avStream->time_base = st.enc->time_base;
        if (!st.video) {
            st.audioFifo = av_audio_fifo_alloc(st.enc->sample_fmt,
                                               st.enc->ch_layout.nb_channels, 1);
            if (!st.audioFifo) return E_OUTOFMEMORY;
        }
    }

    if (!(core.fmt->oformat->flags & AVFMT_NOFILE)) {
        if (core.byteStream) {
            const int kAvioSize = 64 * 1024;
            core.avioBuffer = (uint8_t*)av_malloc(kAvioSize);
            if (!core.avioBuffer) return E_OUTOFMEMORY;
            core.avio = avio_alloc_context(core.avioBuffer, kAvioSize, 1,
                                           core.byteStream.Get(), nullptr,
                                           &AvioWrite, &AvioSeek);
            if (!core.avio) { av_freep(&core.avioBuffer); return E_OUTOFMEMORY; }
            core.fmt->pb = core.avio;
            core.fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        } else {
            if (avio_open(&core.fmt->pb, path.c_str(), AVIO_FLAG_WRITE) < 0)
                return MF_E_INVALIDREQUEST;
        }
    }
    AVDictionary* opts = nullptr;
    if (strcmp(core.fmt->oformat->name, "mp4") == 0 ||
        strcmp(core.fmt->oformat->name, "mov") == 0)
        av_dict_set(&opts, "movflags", "+faststart", 0);
    int r = avformat_write_header(core.fmt, &opts);
    av_dict_free(&opts);
    if (r < 0) return MF_E_INVALIDREQUEST;
    core.headerWritten = true;
    return S_OK;
}

// Core lock held.
HRESULT WriteEncodedFrameLocked(SinkCore& core, SinkStreamCore& st, AVFrame* frame) {
    int r = avcodec_send_frame(st.enc, frame);
    if (r < 0 && r != AVERROR(EAGAIN)) return MF_E_INVALIDREQUEST;
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) return E_OUTOFMEMORY;
    while (avcodec_receive_packet(st.enc, pkt) >= 0) {
        pkt->stream_index = st.avStream->index;
        av_packet_rescale_ts(pkt, st.enc->time_base, st.avStream->time_base);
        av_interleaved_write_frame(core.fmt, pkt);
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    return S_OK;
}

// Core lock held. Flush one encoder (ends that stream's input).
HRESULT FlushEncoderLocked(SinkCore& core, SinkStreamCore& st) {
    if (!st.encode || !st.enc || !core.headerWritten) return S_OK;
    if (!st.video && st.audioFifo) {
        while (av_audio_fifo_size(st.audioFifo) > 0) {
            int want = std::min(av_audio_fifo_size(st.audioFifo),
                                st.enc->frame_size > 0 ? st.enc->frame_size
                                                       : av_audio_fifo_size(st.audioFifo));
            AVFrame* frame = av_frame_alloc();
            if (!frame) return E_OUTOFMEMORY;
            frame->nb_samples = want;
            frame->format = st.enc->sample_fmt;
            frame->sample_rate = st.enc->sample_rate;
            av_channel_layout_copy(&frame->ch_layout, &st.enc->ch_layout);
            if (av_frame_get_buffer(frame, 0) < 0) {
                av_frame_free(&frame);
                return E_OUTOFMEMORY;
            }
            av_audio_fifo_read(st.audioFifo, (void**)frame->data, want);
            frame->pts = st.nextPts;
            st.nextPts += want;
            WriteEncodedFrameLocked(core, st, frame);
            av_frame_free(&frame);
        }
    }
    return WriteEncodedFrameLocked(core, st, nullptr);
}

// Core lock held.
HRESULT FinalizeLocked(SinkCore& core) {
    if (core.finalized) return core.finalizeHr;
    if (!core.headerWritten) {
        // Nothing was written; still open+trailer so the output is a valid
        // (empty) container when streams were configured.
        HRESULT hr = OpenOutputLocked(core);
        if (FAILED(hr)) {
            core.finalized = true;
            core.finalizeHr = hr;
            return hr;
        }
    }
    for (auto& st : core.streams)
        if (!st->removed) FlushEncoderLocked(core, *st);
    int r = av_write_trailer(core.fmt);
    core.finalized = true;
    core.finalizeHr = r < 0 ? MF_E_INVALIDREQUEST : S_OK;
    if (core.avio) {
        avio_flush(core.avio);
        if (core.byteStream) core.byteStream->Flush();
    } else if (core.fmt->pb && !(core.fmt->oformat->flags & AVFMT_NOFILE)) {
        avio_closep(&core.fmt->pb);
    }
    return core.finalizeHr;
}

// Core lock held.
HRESULT ProcessSampleLocked(SinkCore& core, SinkStreamCore& st, IMFSample* sample) {
    if (core.shutdown) return MF_E_SHUTDOWN;
    if (core.finalized) return MF_E_INVALIDREQUEST;
    HRESULT hr = OpenOutputLocked(core);
    if (FAILED(hr)) return hr;
    if (!st.avStream) return MF_E_INVALIDREQUEST;

    ComPtr<IMFMediaBuffer> buffer;
    hr = sample->ConvertToContiguousBuffer(&buffer);
    if (FAILED(hr)) return hr;
    BYTE* data = nullptr;
    DWORD curLen = 0;
    hr = buffer->Lock(&data, nullptr, &curLen);
    if (FAILED(hr)) return hr;
    LONGLONG sampleTime = 0, sampleDuration = 0;
    sample->GetSampleTime(&sampleTime);
    sample->GetSampleDuration(&sampleDuration);
    st.samplesWritten++;

    if (!st.encode) {
        AVPacket* pkt = av_packet_alloc();
        if (!pkt) { buffer->Unlock(); return E_OUTOFMEMORY; }
        if (av_new_packet(pkt, (int)curLen) < 0) {
            av_packet_free(&pkt);
            buffer->Unlock();
            return E_OUTOFMEMORY;
        }
        memcpy(pkt->data, data, curLen);
        buffer->Unlock();
        pkt->stream_index = st.avStream->index;
        pkt->pts = av_rescale_q(sampleTime, AVRational{1, (int)kHnsPerSecond},
                                st.avStream->time_base);
        // MF samples carry PTS only; synthesize monotonic DTS (same scheme
        // as the MF shim's SinkWriter).
        int64_t dts100ns;
        if (!st.video) {
            dts100ns = sampleTime;
        } else if (st.lastDts100ns == INT64_MIN) {
            dts100ns = sampleTime - 2 * sampleDuration;
        } else {
            int64_t step = st.lastDuration100ns > 0 ? st.lastDuration100ns
                                                    : sampleDuration;
            dts100ns = st.lastDts100ns + (step > 0 ? step : 1);
            if (dts100ns > sampleTime) dts100ns = sampleTime;
            if (dts100ns <= st.lastDts100ns) dts100ns = st.lastDts100ns + 1;
        }
        st.lastDts100ns = dts100ns;
        st.lastDuration100ns = sampleDuration;
        pkt->dts = av_rescale_q(dts100ns, AVRational{1, (int)kHnsPerSecond},
                                st.avStream->time_base);
        pkt->duration = sampleDuration > 0
                            ? av_rescale_q(sampleDuration,
                                           AVRational{1, (int)kHnsPerSecond},
                                           st.avStream->time_base)
                            : 0;
        UINT32 clean = 0;
        if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean)
            pkt->flags |= AV_PKT_FLAG_KEY;
        int r = av_interleaved_write_frame(core.fmt, pkt);
        av_packet_free(&pkt);
        return r < 0 ? MF_E_INVALIDREQUEST : S_OK;
    }

    if (st.video) {
        GUID inputSubtype = GUID_NULL;
        st.type->GetGUID(MF_MT_SUBTYPE, &inputSubtype);
        bool rgb32 = (inputSubtype == MFVideoFormat_RGB32);
        int inW = st.enc->width, inH = st.enc->height;
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(st.type.Get(), MF_MT_FRAME_SIZE, &w, &h)) &&
            w > 0 && h > 0) {
            inW = (int)w;
            inH = (int)h;
        }
        AVFrame* frame = av_frame_alloc();
        if (!frame) { buffer->Unlock(); return E_OUTOFMEMORY; }
        frame->width = st.enc->width;
        frame->height = st.enc->height;
        frame->format = st.enc->pix_fmt;
        if (av_frame_get_buffer(frame, 32) < 0) {
            av_frame_free(&frame);
            buffer->Unlock();
            return E_OUTOFMEMORY;
        }
        AVPixelFormat inFmt = rgb32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
        const uint8_t* inPlanes[4] = { data, data + (size_t)inW * inH, nullptr, nullptr };
        int inStrides[4] = { rgb32 ? inW * 4 : inW, inW, 0, 0 };
        st.sws = sws_getCachedContext(st.sws, inW, inH, inFmt,
                                      st.enc->width, st.enc->height,
                                      st.enc->pix_fmt, SWS_BILINEAR,
                                      nullptr, nullptr, nullptr);
        if (!st.sws) {
            av_frame_free(&frame);
            buffer->Unlock();
            return E_OUTOFMEMORY;
        }
        sws_scale(st.sws, inPlanes, inStrides, 0, inH, frame->data, frame->linesize);
        buffer->Unlock();
        frame->pts = av_rescale_q(sampleTime, AVRational{1, (int)kHnsPerSecond},
                                  st.enc->time_base);
        hr = WriteEncodedFrameLocked(core, st, frame);
        av_frame_free(&frame);
        return hr;
    }

    // Audio encode: convert to encoder format, FIFO to frame_size.
    GUID inputSubtype = GUID_NULL;
    st.type->GetGUID(MF_MT_SUBTYPE, &inputSubtype);
    bool floatIn = (inputSubtype == MFAudioFormat_Float);
    int inRate = st.enc->sample_rate, inChannels = st.enc->ch_layout.nb_channels;
    UINT32 v = 0;
    if (SUCCEEDED(st.type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v > 0)
        inRate = (int)v;
    if (SUCCEEDED(st.type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
        inChannels = (int)v;
    int inBytesPerSample = floatIn ? 4 : 2;
    int inSamples = inChannels > 0 ? (int)curLen / (inChannels * inBytesPerSample) : 0;
    if (!st.swr) {
        AVChannelLayout inLayout{};
        av_channel_layout_default(&inLayout, inChannels);
        int r = swr_alloc_set_opts2(&st.swr, &st.enc->ch_layout, st.enc->sample_fmt,
                                    st.enc->sample_rate, &inLayout,
                                    floatIn ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16,
                                    inRate, 0, nullptr);
        av_channel_layout_uninit(&inLayout);
        if (r < 0 || swr_init(st.swr) < 0) {
            buffer->Unlock();
            return E_OUTOFMEMORY;
        }
    }
    int64_t outCapacity = swr_get_out_samples(st.swr, inSamples);
    if (outCapacity < 0) outCapacity = inSamples;
    AVFrame* converted = av_frame_alloc();
    if (!converted) { buffer->Unlock(); return E_OUTOFMEMORY; }
    converted->nb_samples = (int)outCapacity;
    converted->format = st.enc->sample_fmt;
    converted->sample_rate = st.enc->sample_rate;
    av_channel_layout_copy(&converted->ch_layout, &st.enc->ch_layout);
    if (av_frame_get_buffer(converted, 0) < 0) {
        av_frame_free(&converted);
        buffer->Unlock();
        return E_OUTOFMEMORY;
    }
    const uint8_t* inPlanes[1] = { data };
    int convertedSamples = swr_convert(st.swr, converted->data, (int)outCapacity,
                                       inPlanes, inSamples);
    buffer->Unlock();
    if (convertedSamples < 0) {
        av_frame_free(&converted);
        return MF_E_INVALIDREQUEST;
    }
    if (av_audio_fifo_realloc(st.audioFifo,
                              av_audio_fifo_size(st.audioFifo) + convertedSamples) < 0) {
        av_frame_free(&converted);
        return E_OUTOFMEMORY;
    }
    av_audio_fifo_write(st.audioFifo, (void**)converted->data, convertedSamples);
    av_frame_free(&converted);
    int frameSize = st.enc->frame_size > 0 ? st.enc->frame_size : 0;
    while (av_audio_fifo_size(st.audioFifo) > 0 &&
           (frameSize == 0 || av_audio_fifo_size(st.audioFifo) >= frameSize)) {
        int want = frameSize > 0 ? frameSize : av_audio_fifo_size(st.audioFifo);
        AVFrame* frame = av_frame_alloc();
        if (!frame) return E_OUTOFMEMORY;
        frame->nb_samples = want;
        frame->format = st.enc->sample_fmt;
        frame->sample_rate = st.enc->sample_rate;
        av_channel_layout_copy(&frame->ch_layout, &st.enc->ch_layout);
        if (av_frame_get_buffer(frame, 0) < 0) {
            av_frame_free(&frame);
            return E_OUTOFMEMORY;
        }
        av_audio_fifo_read(st.audioFifo, (void**)frame->data, want);
        frame->pts = st.nextPts;
        st.nextPts += want;
        hr = WriteEncodedFrameLocked(core, st, frame);
        av_frame_free(&frame);
        if (FAILED(hr)) return hr;
        if (frameSize == 0) break;
    }
    return S_OK;
}

// ============================================================================
// Stream sink (+ its media type handler)
// ============================================================================
class CStarStreamSink : public IMFStreamSink, public IMFMediaTypeHandler {
    LONG m_cRef = 1;
    std::shared_ptr<SinkCore> m_core;
    std::shared_ptr<SinkStreamCore> m_stream;
    ComPtr<IMFMediaSink> m_sink; // keeps sink alive; cycle broken on Shutdown

public:
    CStarStreamSink(std::shared_ptr<SinkCore> core,
                    std::shared_ptr<SinkStreamCore> stream, IMFMediaSink* sink)
        : m_core(std::move(core)), m_stream(std::move(stream)), m_sink(sink) {
        DllAddRef();
    }
    ~CStarStreamSink() { DllRelease(); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFStreamSink)) {
            *ppv = static_cast<IMFStreamSink*>(this);
        } else if (riid == __uuidof(IMFMediaEventGenerator)) {
            *ppv = static_cast<IMFMediaEventGenerator*>(this);
        } else if (riid == __uuidof(IMFMediaTypeHandler)) {
            *ppv = static_cast<IMFMediaTypeHandler*>(this);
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

    // IMFMediaEventGenerator
    IFACEMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override {
        return m_stream->events->GetEvent(dwFlags, ppEvent);
    }
    IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback,
                                 IUnknown* punkState) override {
        return m_stream->events->BeginGetEvent(pCallback, punkState);
    }
    IFACEMETHODIMP EndGetEvent(IMFAsyncResult* pResult,
                               IMFMediaEvent** ppEvent) override {
        return m_stream->events->EndGetEvent(pResult, ppEvent);
    }
    IFACEMETHODIMP QueueEvent(MediaEventType met, REFGUID guidExtendedType,
                              HRESULT hrStatus,
                              const PROPVARIANT* pvValue) override {
        return m_stream->events->QueueEventParamVar(met, guidExtendedType,
                                                    hrStatus, pvValue);
    }

    // IMFStreamSink
    IFACEMETHODIMP GetMediaSink(IMFMediaSink** ppMediaSink) override {
        if (!ppMediaSink) return E_POINTER;
        *ppMediaSink = m_sink.Get();
        if (*ppMediaSink) (*ppMediaSink)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetIdentifier(DWORD* pdwIdentifier) override {
        if (!pdwIdentifier) return E_POINTER;
        *pdwIdentifier = m_stream->id;
        return S_OK;
    }
    IFACEMETHODIMP GetMediaTypeHandler(IMFMediaTypeHandler** ppHandler) override {
        if (!ppHandler) return E_POINTER;
        *ppHandler = static_cast<IMFMediaTypeHandler*>(this);
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP ProcessSample(IMFSample* pSample) override {
        if (!pSample) return E_POINTER;
        HRESULT hr;
        {
            std::lock_guard<std::mutex> lock(m_core->lock);
            if (m_stream->removed) return MF_E_INVALIDREQUEST;
            hr = ProcessSampleLocked(*m_core, *m_stream, pSample);
        }
        if (SUCCEEDED(hr))
            m_stream->events->QueueEventParamVar(MEStreamSinkRequestSample,
                                                 GUID_NULL, S_OK, nullptr);
        return hr;
    }
    IFACEMETHODIMP PlaceMarker(MFSTREAMSINK_MARKER_TYPE eMarkerType,
                               const PROPVARIANT* /*pvarMarkerValue*/,
                               const PROPVARIANT* pvarContextValue) override {
        // Queue MEStreamSinkMarker carrying the caller's context value.
        PROPVARIANT context;
        PropVariantInit(&context);
        if (pvarContextValue) PropVariantCopy(&context, pvarContextValue);
        HRESULT hr = m_stream->events->QueueEventParamVar(
            MEStreamSinkMarker, GUID_NULL, S_OK,
            pvarContextValue ? &context : nullptr);
        PropVariantClear(&context);
        if (eMarkerType == MFSTREAMSINK_MARKER_ENDOFSEGMENT) {
            // Nothing extra to write: samples are muxed as they arrive.
        }
        return hr;
    }
    IFACEMETHODIMP Flush() override {
        // Samples are written synchronously; there is no queued data to
        // drop. (Flushing an FFmpeg encoder would end the stream, so it
        // only happens at finalize.)
        return S_OK;
    }

    // IMFMediaTypeHandler
    IFACEMETHODIMP IsMediaTypeSupported(IMFMediaType* pMediaType,
                                        IMFMediaType** ppMediaType) override {
        if (ppMediaType) *ppMediaType = nullptr;
        if (!pMediaType) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_core->lock);
        SinkStreamCore probe;
        HRESULT hr = ConfigureStreamLocked(*m_core, probe, pMediaType);
        if (FAILED(hr)) return MF_E_INVALIDMEDIATYPE;
        if (ppMediaType) {
            *ppMediaType = probe.type.Get();
            if (*ppMediaType) (*ppMediaType)->AddRef();
        }
        return S_OK;
    }
    IFACEMETHODIMP GetMediaTypeCount(DWORD* pdwTypeCount) override {
        if (!pdwTypeCount) return E_POINTER;
        *pdwTypeCount = 1;
        return S_OK;
    }
    IFACEMETHODIMP GetMediaTypeByIndex(DWORD dwIndex,
                                       IMFMediaType** ppType) override {
        if (!ppType) return E_POINTER;
        *ppType = nullptr;
        if (dwIndex != 0) return MF_E_NO_MORE_TYPES;
        std::lock_guard<std::mutex> lock(m_core->lock);
        if (!m_stream->type) return MF_E_NOT_INITIALIZED;
        ComPtr<IMFMediaType> clone;
        HRESULT hr = CloneType(m_stream->type.Get(), clone);
        if (FAILED(hr)) return hr;
        *ppType = clone.Detach();
        return S_OK;
    }
    IFACEMETHODIMP SetCurrentMediaType(IMFMediaType* pMediaType) override {
        if (!pMediaType) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_core->lock);
        if (m_core->headerWritten || m_core->finalized)
            return MF_E_INVALIDREQUEST; // too late: header already written
        return ConfigureStreamLocked(*m_core, *m_stream, pMediaType);
    }
    IFACEMETHODIMP GetCurrentMediaType(IMFMediaType** ppType) override {
        if (!ppType) return E_POINTER;
        *ppType = nullptr;
        std::lock_guard<std::mutex> lock(m_core->lock);
        if (!m_stream->type) return MF_E_NOT_INITIALIZED;
        ComPtr<IMFMediaType> clone;
        HRESULT hr = CloneType(m_stream->type.Get(), clone);
        if (FAILED(hr)) return hr;
        *ppType = clone.Detach();
        return S_OK;
    }
    IFACEMETHODIMP GetMajorType(GUID* pguidMajorType) override {
        if (!pguidMajorType) return E_POINTER;
        *pguidMajorType = m_stream->video ? MFMediaType_Video : MFMediaType_Audio;
        return S_OK;
    }
};

// ============================================================================
// Media sink
// ============================================================================
class CStarMediaSink : public IMFFinalizableMediaSink,
                       public IMFAttributes,
                       public IMFClockStateSink {
    LONG m_cRef = 1;
    std::shared_ptr<SinkCore> m_core;
    ComPtr<IMFAttributes> m_attrs;
    std::vector<ComPtr<CStarStreamSink>> m_streamSinks; // parallel to core streams

    // Pull URL/container/byte-stream from the attribute store into the core.
    // Core lock held.
    void SyncAttributesLocked() {
        LPWSTR url = nullptr;
        UINT32 len = 0;
        if (m_attrs && SUCCEEDED(m_attrs->GetAllocatedString(
                           STAR_MF_SINK_OUTPUT_URL, &url, &len)) && url) {
            m_core->url = url;
            CoTaskMemFree(url);
        }
        LPWSTR container = nullptr;
        if (m_attrs && SUCCEEDED(m_attrs->GetAllocatedString(
                           STAR_MF_SINK_CONTAINER, &container, &len)) && container) {
            m_core->containerKey = container;
            CoTaskMemFree(container);
        }
        ComPtr<IMFByteStream> byteStream;
        if (m_attrs && SUCCEEDED(m_attrs->GetUnknown(
                           STAR_MF_SINK_OUTPUT_BYTE_STREAM,
                           __uuidof(IMFByteStream), (void**)&byteStream)) &&
            byteStream)
            m_core->byteStream = byteStream;
    }
    void QueueStreamEvent(MediaEventType type) {
        std::vector<std::shared_ptr<SinkStreamCore>> streams;
        {
            std::lock_guard<std::mutex> lock(m_core->lock);
            streams = m_core->streams;
        }
        for (auto& st : streams)
            if (!st->removed)
                st->events->QueueEventParamVar(type, GUID_NULL, S_OK, nullptr);
    }

public:
    explicit CStarMediaSink(const SinkContainer* preset)
        : m_core(std::make_shared<SinkCore>()) {
        DllAddRef();
        m_core->preset = preset;
        MFCreateAttributes(&m_attrs, 4);
        if (m_attrs && preset)
            m_attrs->SetString(STAR_MF_SINK_CONTAINER, preset->key);
    }
    ~CStarMediaSink() { DllRelease(); }

    // Used by the activate to hand over its attribute store contents.
    void AdoptAttributes(IMFAttributes* attrs) {
        if (!attrs || !m_attrs) return;
        LPWSTR s = nullptr;
        UINT32 len = 0;
        if (SUCCEEDED(attrs->GetAllocatedString(STAR_MF_SINK_OUTPUT_URL, &s, &len)) && s) {
            m_attrs->SetString(STAR_MF_SINK_OUTPUT_URL, s);
            CoTaskMemFree(s);
        }
        s = nullptr;
        if (SUCCEEDED(attrs->GetAllocatedString(STAR_MF_SINK_CONTAINER, &s, &len)) && s) {
            m_attrs->SetString(STAR_MF_SINK_CONTAINER, s);
            CoTaskMemFree(s);
        }
        ComPtr<IUnknown> unk;
        if (SUCCEEDED(attrs->GetUnknown(STAR_MF_SINK_OUTPUT_BYTE_STREAM,
                                        __uuidof(IUnknown), (void**)&unk)) && unk)
            m_attrs->SetUnknown(STAR_MF_SINK_OUTPUT_BYTE_STREAM, unk.Get());
        std::lock_guard<std::mutex> lock(m_core->lock);
        SyncAttributesLocked();
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaSink) ||
            riid == __uuidof(IMFFinalizableMediaSink)) {
            *ppv = static_cast<IMFFinalizableMediaSink*>(this);
        } else if (riid == __uuidof(IMFAttributes)) {
            *ppv = static_cast<IMFAttributes*>(this);
        } else if (riid == __uuidof(IMFClockStateSink)) {
            *ppv = static_cast<IMFClockStateSink*>(this);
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

    STAR_ATTRIBUTES_FORWARD()
    IFACEMETHODIMP SetString(REFGUID k, LPCWSTR v) override {
        if (!m_attrs) return E_OUTOFMEMORY;
        HRESULT hr = m_attrs->SetString(k, v);
        if (SUCCEEDED(hr)) {
            std::lock_guard<std::mutex> lock(m_core->lock);
            SyncAttributesLocked();
        }
        return hr;
    }
    IFACEMETHODIMP SetUnknown(REFGUID k, IUnknown* v) override {
        if (!m_attrs) return E_OUTOFMEMORY;
        HRESULT hr = m_attrs->SetUnknown(k, v);
        if (SUCCEEDED(hr)) {
            std::lock_guard<std::mutex> lock(m_core->lock);
            SyncAttributesLocked();
        }
        return hr;
    }

    // IMFMediaSink
    IFACEMETHODIMP GetCharacteristics(DWORD* pdwCharacteristics) override {
        if (!pdwCharacteristics) return E_POINTER;
        // Timestamp-driven muxer: the presentation clock never gates samples.
        *pdwCharacteristics = MEDIASINK_RATELESS;
        return S_OK;
    }
    IFACEMETHODIMP AddStreamSink(DWORD dwStreamSinkIdentifier,
                                 IMFMediaType* pMediaType,
                                 IMFStreamSink** ppStreamSink) override {
        if (!pMediaType || !ppStreamSink) return E_POINTER;
        *ppStreamSink = nullptr;
        auto stream = std::make_shared<SinkStreamCore>();
        stream->id = dwStreamSinkIdentifier;
        {
            std::lock_guard<std::mutex> lock(m_core->lock);
            if (m_core->shutdown) return MF_E_SHUTDOWN;
            if (m_core->headerWritten || m_core->finalized)
                return MF_E_INVALIDREQUEST;
            for (auto& existing : m_core->streams)
                if (!existing->removed && existing->id == dwStreamSinkIdentifier)
                    return MF_E_INVALIDREQUEST;
            SyncAttributesLocked();
            HRESULT hr = ConfigureStreamLocked(*m_core, *stream, pMediaType);
            if (FAILED(hr)) return hr;
            ComPtr<CStarStreamSink> streamSink(
                new CStarStreamSink(m_core, stream, this));
            m_core->streams.push_back(stream);
            m_streamSinks.push_back(streamSink); // parallel to core streams
            *ppStreamSink = streamSink.Detach();
        }
        return S_OK;
    }
    IFACEMETHODIMP RemoveStreamSink(DWORD dwStreamSinkIdentifier) override {
        std::lock_guard<std::mutex> lock(m_core->lock);
        if (m_core->headerWritten) return MF_E_INVALIDREQUEST;
        for (auto& st : m_core->streams) {
            if (!st->removed && st->id == dwStreamSinkIdentifier) {
                st->removed = true;
                return S_OK;
            }
        }
        return MF_E_INVALIDSTREAMNUMBER;
    }
    IFACEMETHODIMP GetStreamSinkCount(DWORD* pcStreamSinkCount) override {
        if (!pcStreamSinkCount) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_core->lock);
        DWORD count = 0;
        for (auto& st : m_core->streams)
            if (!st->removed) count++;
        *pcStreamSinkCount = count;
        return S_OK;
    }
    IFACEMETHODIMP GetStreamSinkByIndex(DWORD dwIndex,
                                        IMFStreamSink** ppStreamSink) override {
        if (!ppStreamSink) return E_POINTER;
        *ppStreamSink = nullptr;
        std::lock_guard<std::mutex> lock(m_core->lock);
        DWORD seen = 0;
        for (size_t i = 0; i < m_core->streams.size(); i++) {
            if (m_core->streams[i]->removed) continue;
            if (seen == dwIndex) {
                *ppStreamSink = m_streamSinks[i].Get();
                (*ppStreamSink)->AddRef();
                return S_OK;
            }
            seen++;
        }
        return MF_E_INVALIDSTREAMNUMBER;
    }
    IFACEMETHODIMP GetStreamSinkById(DWORD dwStreamSinkIdentifier,
                                     IMFStreamSink** ppStreamSink) override {
        if (!ppStreamSink) return E_POINTER;
        *ppStreamSink = nullptr;
        std::lock_guard<std::mutex> lock(m_core->lock);
        for (size_t i = 0; i < m_core->streams.size(); i++) {
            if (!m_core->streams[i]->removed &&
                m_core->streams[i]->id == dwStreamSinkIdentifier) {
                *ppStreamSink = m_streamSinks[i].Get();
                (*ppStreamSink)->AddRef();
                return S_OK;
            }
        }
        return MF_E_INVALIDSTREAMNUMBER;
    }
    IFACEMETHODIMP SetPresentationClock(IMFPresentationClock* pPresentationClock) override {
        ComPtr<IMFPresentationClock> old;
        {
            std::lock_guard<std::mutex> lock(m_core->lock);
            old = m_core->clock;
            m_core->clock = pPresentationClock;
        }
        if (old) old->RemoveClockStateSink(this);
        if (pPresentationClock)
            pPresentationClock->AddClockStateSink(this);
        return S_OK;
    }
    IFACEMETHODIMP GetPresentationClock(IMFPresentationClock** ppPresentationClock) override {
        if (!ppPresentationClock) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_core->lock);
        *ppPresentationClock = m_core->clock.Get();
        if (*ppPresentationClock) (*ppPresentationClock)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP Shutdown() override {
        ComPtr<IMFPresentationClock> clock;
        {
            std::lock_guard<std::mutex> lock(m_core->lock);
            if (m_core->shutdown) return S_OK;
            // Best effort: a forgotten finalize must not leave a
            // header-only file behind.
            if (m_core->headerWritten && !m_core->finalized)
                FinalizeLocked(*m_core);
            m_core->shutdown = true;
            clock = m_core->clock;
            m_core->clock.Reset();
            for (auto& st : m_core->streams) st->events->Shutdown();
        }
        // Outside the lock: the clock may call back synchronously.
        if (clock) clock->RemoveClockStateSink(this);
        // Break sink <-> stream-sink reference cycle.
        std::vector<ComPtr<CStarStreamSink>> sinks;
        {
            std::lock_guard<std::mutex> lock(m_core->lock);
            sinks.swap(m_streamSinks);
        }
        return S_OK;
    }

    // IMFFinalizableMediaSink (synchronous finalize; callback invoked
    // before BeginFinalize returns)
    IFACEMETHODIMP BeginFinalize(IMFAsyncCallback* pCallback,
                                 IUnknown* punkState) override {
        HRESULT hr;
        {
            std::lock_guard<std::mutex> lock(m_core->lock);
            SyncAttributesLocked();
            hr = FinalizeLocked(*m_core);
        }
        if (pCallback) {
            ComPtr<IMFAsyncResult> result;
            if (SUCCEEDED(StarCreateAsyncResult(nullptr, pCallback, punkState,
                                              &result))) {
                result->SetStatus(hr);
                pCallback->Invoke(result.Get());
            }
        }
        return S_OK;
    }
    IFACEMETHODIMP EndFinalize(IMFAsyncResult* pResult) override {
        if (pResult) {
            HRESULT status = pResult->GetStatus();
            if (FAILED(status)) return status;
        }
        std::lock_guard<std::mutex> lock(m_core->lock);
        return m_core->finalizeHr;
    }

    // IMFClockStateSink (recorded + forwarded as stream-sink events;
    // muxing itself is timestamp-driven)
    IFACEMETHODIMP OnClockStart(MFTIME, LONGLONG) override {
        QueueStreamEvent(MEStreamSinkStarted);
        QueueStreamEvent(MEStreamSinkRequestSample);
        return S_OK;
    }
    IFACEMETHODIMP OnClockStop(MFTIME) override {
        QueueStreamEvent(MEStreamSinkStopped);
        return S_OK;
    }
    IFACEMETHODIMP OnClockPause(MFTIME) override {
        QueueStreamEvent(MEStreamSinkPaused);
        return S_OK;
    }
    IFACEMETHODIMP OnClockRestart(MFTIME) override {
        QueueStreamEvent(MEStreamSinkStarted);
        return S_OK;
    }
    IFACEMETHODIMP OnClockSetRate(MFTIME, float) override {
        QueueStreamEvent(MEStreamSinkRateChanged);
        return S_OK;
    }
};

// ============================================================================
// IMFActivate for sinks
// ============================================================================
class CStarSinkActivate : public IMFActivate {
    LONG m_cRef = 1;
    ComPtr<IMFAttributes> m_attrs;
    const SinkContainer* m_preset;
    ComPtr<IMFMediaSink> m_object;

public:
    explicit CStarSinkActivate(const SinkContainer* preset) : m_preset(preset) {
        DllAddRef();
        MFCreateAttributes(&m_attrs, 4);
        if (m_attrs && preset)
            m_attrs->SetString(STAR_MF_SINK_CONTAINER, preset->key);
    }
    ~CStarSinkActivate() { DllRelease(); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAttributes) ||
            riid == __uuidof(IMFActivate)) {
            *ppv = static_cast<IMFActivate*>(this);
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

    STAR_ATTRIBUTES_FORWARD()
    IFACEMETHODIMP SetString(REFGUID k, LPCWSTR v) override {
        return m_attrs ? m_attrs->SetString(k, v) : E_OUTOFMEMORY;
    }
    IFACEMETHODIMP SetUnknown(REFGUID k, IUnknown* v) override {
        return m_attrs ? m_attrs->SetUnknown(k, v) : E_OUTOFMEMORY;
    }

    IFACEMETHODIMP ActivateObject(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        ComPtr<CStarMediaSink> sink(new CStarMediaSink(m_preset));
        sink->AdoptAttributes(m_attrs.Get());
        HRESULT hr = sink->QueryInterface(riid, ppv);
        if (SUCCEEDED(hr)) m_object = sink;
        return hr;
    }
    IFACEMETHODIMP ShutdownObject() override {
        if (m_object) {
            m_object->Shutdown();
            m_object.Reset();
        }
        return S_OK;
    }
    IFACEMETHODIMP DetachObject() override {
        m_object.Reset();
        return S_OK;
    }
};

} // namespace

// ============================================================================
// Public API
// ============================================================================
HRESULT StarCreateSinkObject(REFCLSID clsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(clsid, CLSID_StarPlayerSinkActivate)) {
        auto* obj = new (std::nothrow) CStarSinkActivate(nullptr);
        if (!obj) return E_OUTOFMEMORY;
        HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }
    const SinkContainer* container = ContainerByClsid(clsid);
    if (!container) return S_FALSE;
    if (riid == __uuidof(IMFActivate)) {
        auto* obj = new (std::nothrow) CStarSinkActivate(container);
        if (!obj) return E_OUTOFMEMORY;
        HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }
    auto* obj = new (std::nothrow) CStarMediaSink(container);
    if (!obj) return E_OUTOFMEMORY;
    HRESULT hr = obj->QueryInterface(riid, ppv);
    obj->Release();
    return hr;
}

HRESULT StarRegisterMediaSinks(const wchar_t* dllPath, std::wstring& report) {
    if (!dllPath || !*dllPath) {
        report += L"StarRegisterMediaSinks: empty dllPath\r\n";
        return E_INVALIDARG;
    }
    for (const auto& container : kContainers) {
        RegisterComClass(*container.clsid, container.name, dllPath);
        report += L"sink-";
        report += container.key;
        report += L" (" + ClsidToString(*container.clsid) + L"): registered";
        if (!av_guess_format(container.muxer, nullptr, nullptr))
            report += L" (WARNING: no " + Widen(container.muxer) +
                      L" muxer in this FFmpeg build)";
        report += L"\r\n";
    }
    RegisterComClass(CLSID_StarPlayerSinkActivate,
                     L"StarPlayer Media Sink Activate", dllPath);
    report += L"sink-activate (" + ClsidToString(CLSID_StarPlayerSinkActivate) +
              L"): registered\r\n";
    return S_OK;
}

HRESULT StarUnregisterMediaSinks(std::wstring& report) {
    for (const auto& container : kContainers) {
        UnregisterComClass(*container.clsid);
        report += L"sink-";
        report += container.key;
        report += L": unregistered\r\n";
    }
    UnregisterComClass(CLSID_StarPlayerSinkActivate);
    report += L"sink-activate: unregistered\r\n";
    return S_OK;
}

std::wstring StarMediaSinkReport() {
    std::wstring out = L"StarPlayer media sinks (IMFMediaSink, FFmpeg muxers):\r\n";
    for (const auto& container : kContainers) {
        wchar_t buf[512];
        swprintf_s(buf, L"  sink-%-5s %s %s muxer=%s\r\n", container.key,
                   ClsidToString(*container.clsid).c_str(), container.name,
                   av_guess_format(container.muxer, nullptr, nullptr)
                       ? L"available" : L"MISSING");
        out += buf;
    }
    out += L"  sink-activate ";
    out += ClsidToString(CLSID_StarPlayerSinkActivate);
    out += L" (STAR_MF_SINK_OUTPUT_URL / STAR_MF_SINK_CONTAINER / "
           L"STAR_MF_SINK_OUTPUT_BYTE_STREAM attributes)\r\n";
    return out;
}
