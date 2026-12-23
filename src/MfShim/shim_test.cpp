// StarPlayer MF shim smoke test. Uses ONLY the public MF headers and the
// shim DLLs' import libraries (mfplat/mf/mfreadwrite) -- no StarPlayer
// internals, no FFmpeg headers. On a machine without Media Foundation this
// exercises the app-local shim DLLs copied beside the executable; on a
// normal machine it exercises stock MF (same API surface either way).
//
// Usage: shim_test <media-file-or-url> [max-samples] [--decode] [--sink-test]
//        [--session-test] [--capture-test] [--tee-test] [--sequencer-test]
//        [--scrub-test]
//   --session-test: partial topology file -> EVR(headless)+SAR through
//     MFCreateMediaSession; requires MESessionStarted/Ended and presented
//     frames > 0 (shim-private renderer stats), then capture enumeration.
//   --capture-test: MFEnumDeviceSources enumeration only.
//   --tee-test: video -> tee -> EVR(headless) + MKV archive sink; counts
//     presented vs sink samples and re-opens the MKV.
//   --sequencer-test: two clips back-to-back via MFCreateSequencerSource
//     (MENewPresentation queueing); presented ~= sum of both clips.
//   --scrub-test: rate-0 scrub seeks (midpoint + fwd/back steps), reverse
//     stepping, resume, seek while playing, thinned 4x to the end.
//   default: compressed passthrough samples
//   --decode: SetCurrentMediaType to NV12 (video) / PCM (audio) first
//   --sink-test: additionally write MKV (stream-copy from the input file,
//     plus NV12->H.264 encode) and WebM (NV12->VP9/VP8 encode) through
//     MFCreateSinkWriterFromURL beside the input file, then re-open each
//     with MFCreateSourceReaderFromURL and verify streams/sample counts.
//     Prints PASS/FAIL/SKIP lines; temp outputs are deleted.
// Exit code 0 when at least one sample was read (and no sink FAIL), else 1.
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <atomic>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>
#include <cstdlib>

#ifdef __MINGW32__
// mingw guiddef.h references GUID_NULL without declaring it.
static const GUID GUID_NULL = { 0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0} };
#endif

// COM interfaces implemented OUTSIDE this translation unit (in the shim
// DLLs) must have external linkage -- do NOT move these into the anonymous
// namespace below. With internal linkage GCC is entitled to assume every
// derivation is visible in this TU ("derivations known"); since the only
// visible derivations leave these methods pure, -O2/-O3 devirtualization
// replaces calls such as GetPresentedCount()/AppendTopology() with a
// direct call to __cxa_pure_virtual (a weak undefined symbol here, so the
// call jumps to address 0 and crashes). That was the -O3 session-test
// crash that pinned releases to -O1. External linkage makes the compiler
// keep the ordinary vtable call, as COM requires.
// StarPlayer shim-private renderer stats (src/MfShim/mf_session.h):
// {9B4E2A11-7C3F-4D88-A612-3E91F0B4C811} / ...C812 for v2.
struct IStarShimRendererStats : IUnknown {
    virtual UINT64 STDMETHODCALLTYPE GetPresentedCount() = 0;
    virtual UINT64 STDMETHODCALLTYPE GetDroppedCount() = 0;
    virtual BOOL STDMETHODCALLTYPE IsNullRenderer() = 0;
};
struct IStarShimRendererStats2 : IStarShimRendererStats {
    virtual LONGLONG STDMETHODCALLTYPE GetLastPresentedTime() = 0;
};
#ifdef __MINGW32__
// mingw mfidl.h does not define the sequencer interfaces (see
// src/MfShim/mf_session.h); declare them with their real IIDs. (MSVC's
// mfidl.h defines both, with external linkage, so nothing is needed there.)
struct IMFSequencerSource : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE AppendTopology(
        IMFTopology* pTopology, DWORD dwFlags, DWORD* pdwId) = 0;
    virtual HRESULT STDMETHODCALLTYPE DeleteTopology(DWORD dwId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPresentationContext(
        IMFPresentationDescriptor* pPD, DWORD* pdwId,
        IMFTopology** ppTopology) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateTopology(
        DWORD dwId, IMFTopology* pTopology) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateTopologyFlags(
        DWORD dwId, DWORD dwFlags) = 0;
};
struct IMFMediaSourceTopologyProvider : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMediaSourceTopology(
        IMFPresentationDescriptor* pPresentationDescriptor,
        IMFTopology** ppTopology) = 0;
};
#endif

namespace {
template <typename T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    explicit ComPtr(T* ptr) : p(ptr) {}
    ComPtr(const ComPtr& o) : p(o.p) { if (p) p->AddRef(); }
    ComPtr& operator=(const ComPtr& o) {
        if (o.p) o.p->AddRef();
        if (p) p->Release();
        p = o.p;
        return *this;
    }
    ~ComPtr() { if (p) p->Release(); }
    T* operator->() const { return p; }
    T** ReleaseAndGetAddressOf() { if (p) { p->Release(); p = nullptr; } return &p; }
    explicit operator bool() const { return p != nullptr; }
};

const char* MajorName(REFGUID major) {
    if (IsEqualGUID(major, MFMediaType_Video)) return "video";
    if (IsEqualGUID(major, MFMediaType_Audio)) return "audio";
    return "other";
}

void PrintSubtype(REFGUID subtype) {
    // FourCC/WAVE-tag GUIDs carry the tag in Data1.
    if (subtype.Data2 == 0x0000 && subtype.Data3 == 0x0010 && subtype.Data1 > 0xFFFF) {
        char tag[5] = { (char)(subtype.Data1 & 0xFF),
                        (char)((subtype.Data1 >> 8) & 0xFF),
                        (char)((subtype.Data1 >> 16) & 0xFF),
                        (char)((subtype.Data1 >> 24) & 0xFF), 0 };
        printf("'%s'", tag);
    } else if (subtype.Data2 == 0x0000 && subtype.Data3 == 0x0010) {
        printf("wavetag 0x%04lX", (unsigned long)subtype.Data1);
    } else {
        wchar_t buf[64];
        StringFromGUID2(subtype, buf, 64);
        printf("%ls", buf);
    }
}

// ---------------------------------------------------------------------------
// --sink-test helpers (public MF API only)
// ---------------------------------------------------------------------------
GUID FourccGuid(char a, char b, char c, char d) {
    GUID g = { (DWORD)((BYTE)a | ((BYTE)b << 8) | ((BYTE)c << 16) |
                       ((BYTE)d << 24)),
               0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} };
    return g;
}

ComPtr<IMFMediaType> MakeVideoType(REFGUID subtype, UINT32 w, UINT32 h,
                                   UINT32 fpsNum, UINT32 fpsDen) {
    ComPtr<IMFMediaType> type;
    if (FAILED(MFCreateMediaType(type.ReleaseAndGetAddressOf()))) return type;
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetGUID(MF_MT_SUBTYPE, subtype);
    type->SetUINT64(MF_MT_FRAME_SIZE, ((UINT64)w << 32) | h);
    type->SetUINT64(MF_MT_FRAME_RATE, ((UINT64)fpsNum << 32) | fpsDen);
    type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    return type;
}

ComPtr<IMFSample> MakeSample(const BYTE* data, DWORD size, LONGLONG time,
                             LONGLONG duration) {
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateSample(sample.ReleaseAndGetAddressOf())) ||
        FAILED(MFCreateMemoryBuffer(size, buffer.ReleaseAndGetAddressOf())))
        return ComPtr<IMFSample>();
    BYTE* dst = nullptr;
    DWORD maxLen = 0;
    if (FAILED(buffer->Lock(&dst, &maxLen, nullptr)) || maxLen < size) {
        if (dst) buffer->Unlock();
        return ComPtr<IMFSample>();
    }
    memcpy(dst, data, size);
    buffer->Unlock();
    buffer->SetCurrentLength(size);
    sample->AddBuffer(buffer.p);
    sample->SetSampleTime(time);
    sample->SetSampleDuration(duration);
    return sample;
}

// Re-open a written file; returns sample count or -1, prints stream info.
int VerifyWrittenFile(const wchar_t* path, const char* label) {
    ComPtr<IMFSourceReader> reader;
    HRESULT hr = MFCreateSourceReaderFromURL(path, nullptr,
                                             reader.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("sink-test FAIL: %s re-open failed 0x%08lX\n", label,
               (unsigned long)hr);
        return -1;
    }
    int streams = 0;
    for (DWORD i = 0;; i++) {
        ComPtr<IMFMediaType> type;
        if (FAILED(reader->GetNativeMediaType(i, 0, type.ReleaseAndGetAddressOf())))
            break;
        streams++;
        GUID major = GUID_NULL, subtype = GUID_NULL;
        type->GetGUID(MF_MT_MAJOR_TYPE, &major);
        type->GetGUID(MF_MT_SUBTYPE, &subtype);
        printf("sink-test %s stream %lu: %s subtype ", label,
               (unsigned long)i, MajorName(major));
        PrintSubtype(subtype);
        printf("\n");
    }
    int samples = 0;
    for (int n = 0; n < 500; n++) {
        DWORD actualIndex = 0, flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(MF_SOURCE_READER_ANY_STREAM, 0, &actualIndex,
                                &flags, &timestamp,
                                sample.ReleaseAndGetAddressOf());
        if (FAILED(hr)) break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (sample) samples++;
    }
    printf("sink-test %s: %d streams, %d samples re-opened\n", label, streams,
           samples);
    return (streams > 0 && samples > 0) ? samples : -1;
}

std::wstring SinkTestPath(const wchar_t* inputUrl, const wchar_t* suffix) {
    std::wstring path(inputUrl);
    size_t slash = path.find_last_of(L"\\/");
    std::wstring dir = slash == std::wstring::npos
                           ? std::wstring()
                           : path.substr(0, slash + 1);
    return dir + L"shim_sink_test" + suffix;
}

// NV12 encode through the sink writer into `path` with target `subtype`.
HRESULT WriteNv12Encode(const wchar_t* path, REFGUID subtype) {
    const UINT32 w = 320, h = 240;
    const int frames = 10;
    ComPtr<IMFSinkWriter> writer;
    HRESULT hr = MFCreateSinkWriterFromURL(path, nullptr, nullptr,
                                           writer.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    DWORD streamIndex = 0;
    ComPtr<IMFMediaType> target = MakeVideoType(subtype, w, h, 30, 1);
    target->SetUINT32(MF_MT_AVG_BITRATE, 800000);
    hr = writer->AddStream(target.p, &streamIndex);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaType> input = MakeVideoType(MFVideoFormat_NV12, w, h, 30, 1);
    hr = writer->SetInputMediaType(streamIndex, input.p, nullptr);
    if (FAILED(hr)) return hr;
    hr = writer->BeginWriting();
    if (FAILED(hr)) return hr;
    size_t nv12Size = (size_t)w * h * 3 / 2;
    BYTE* nv12 = (BYTE*)malloc(nv12Size);
    if (!nv12) return E_OUTOFMEMORY;
    for (int i = 0; i < frames && SUCCEEDED(hr); i++) {
        memset(nv12, 60 + i * 8, (size_t)w * h);
        memset(nv12 + (size_t)w * h, 128, (size_t)w * h / 2);
        ComPtr<IMFSample> sample = MakeSample(
            nv12, (DWORD)nv12Size, (LONGLONG)i * 10000000 / 30, 10000000 / 30);
        if (sample) hr = writer->WriteSample(streamIndex, sample.p);
    }
    free(nv12);
    if (SUCCEEDED(hr)) hr = writer->Finalize();
    return hr;
}

// Returns number of FAILs.
int RunSinkTest(const wchar_t* inputUrl) {
    int fails = 0;

    // 1) MKV stream-copy: compressed samples from the input file.
    {
        std::wstring path = SinkTestPath(inputUrl, L"_copy.mkv");
        ComPtr<IMFSourceReader> reader;
        HRESULT hr = MFCreateSourceReaderFromURL(
            inputUrl, nullptr, reader.ReleaseAndGetAddressOf());
        ComPtr<IMFMediaType> native;
        if (SUCCEEDED(hr))
            hr = reader->GetNativeMediaType(0, 0, native.ReleaseAndGetAddressOf());
        GUID subtype = GUID_NULL;
        if (native) native->GetGUID(MF_MT_SUBTYPE, &subtype);
        bool rawInput = IsEqualGUID(subtype, MFVideoFormat_NV12) ||
                        IsEqualGUID(subtype, MFVideoFormat_RGB32);
        if (FAILED(hr) || !native || rawInput) {
            printf("sink-test SKIP: MKV stream-copy (no compressed input "
                   "stream, hr=0x%08lX)\n", (unsigned long)hr);
        } else {
            ComPtr<IMFSinkWriter> writer;
            hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr,
                                           writer.ReleaseAndGetAddressOf());
            DWORD streamIndex = 0;
            if (SUCCEEDED(hr)) hr = writer->AddStream(native.p, &streamIndex);
            if (SUCCEEDED(hr))
                hr = writer->SetInputMediaType(streamIndex, native.p, nullptr);
            if (SUCCEEDED(hr)) hr = writer->BeginWriting();
            int written = 0;
            for (int n = 0; SUCCEEDED(hr) && n < 60; n++) {
                DWORD actualIndex = 0, flags = 0;
                LONGLONG timestamp = 0;
                ComPtr<IMFSample> sample;
                hr = reader->ReadSample(0, 0, &actualIndex, &flags, &timestamp,
                                        sample.ReleaseAndGetAddressOf());
                if (FAILED(hr)) break;
                if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
                if (!sample) continue;
                hr = writer->WriteSample(streamIndex, sample.p);
                if (SUCCEEDED(hr)) written++;
            }
    if (SUCCEEDED(hr)) hr = writer->Finalize();
            if (FAILED(hr) || written == 0) {
                printf("sink-test FAIL: MKV stream-copy write hr=0x%08lX "
                       "written=%d\n", (unsigned long)hr, written);
                fails++;
            } else if (VerifyWrittenFile(path.c_str(), "mkv-copy") > 0) {
                printf("sink-test PASS: MKV stream-copy (%d samples written)\n",
                       written);
            } else {
                printf("sink-test FAIL: MKV stream-copy verify\n");
                fails++;
            }
            DeleteFileW(path.c_str());
        }
    }

    // 2) MKV encode: NV12 -> H.264 target.
    {
        std::wstring path = SinkTestPath(inputUrl, L"_encode.mkv");
        HRESULT hr = WriteNv12Encode(path.c_str(), FourccGuid('H', '2', '6', '4'));
        if (hr == MF_E_INVALIDMEDIATYPE) {
            printf("sink-test SKIP: MKV NV12 encode (no H.264/MPEG-4 encoder "
                   "in this FFmpeg build)\n");
        } else if (FAILED(hr)) {
            printf("sink-test FAIL: MKV NV12 encode hr=0x%08lX\n",
                   (unsigned long)hr);
            fails++;
        } else if (VerifyWrittenFile(path.c_str(), "mkv-encode") > 0) {
            printf("sink-test PASS: MKV NV12->H.264 encode\n");
        } else {
            printf("sink-test FAIL: MKV NV12 encode verify\n");
            fails++;
        }
        DeleteFileW(path.c_str());
    }

    // 3) WebM encode: NV12 -> VP9 target (VP8 fallback inside the muxer
    //    when the target is raw; here the compressed target is explicit).
    {
        std::wstring path = SinkTestPath(inputUrl, L"_encode.webm");
        HRESULT hr = WriteNv12Encode(path.c_str(), FourccGuid('V', 'P', '9', '0'));
        if (hr == MF_E_INVALIDMEDIATYPE) {
            // Try VP8 target before giving up.
            hr = WriteNv12Encode(path.c_str(), FourccGuid('V', 'P', '8', '0'));
        }
        if (hr == MF_E_INVALIDMEDIATYPE) {
            printf("sink-test SKIP: WebM NV12 encode (no VP9/VP8 encoder in "
                   "this FFmpeg build)\n");
        } else if (FAILED(hr)) {
            printf("sink-test FAIL: WebM NV12 encode hr=0x%08lX\n",
                   (unsigned long)hr);
            fails++;
        } else if (VerifyWrittenFile(path.c_str(), "webm-encode") > 0) {
            printf("sink-test PASS: WebM NV12->VP9/VP8 encode\n");
        } else {
            printf("sink-test FAIL: WebM NV12 encode verify\n");
            fails++;
        }
        DeleteFileW(path.c_str());
    }

    // 4) WebM raw target: NV12 in, NV12 target type -- the muxer must pick
    //    the container codec (VP9/VP8) itself, like the Star media sink.
    {
        std::wstring path = SinkTestPath(inputUrl, L"_raw.webm");
        HRESULT hr = WriteNv12Encode(path.c_str(), MFVideoFormat_NV12);
        if (hr == MF_E_INVALIDMEDIATYPE) {
            printf("sink-test SKIP: WebM raw-target encode (no VP9/VP8 "
                   "encoder in this FFmpeg build)\n");
        } else if (FAILED(hr)) {
            printf("sink-test FAIL: WebM raw-target encode hr=0x%08lX\n",
                   (unsigned long)hr);
            fails++;
        } else if (VerifyWrittenFile(path.c_str(), "webm-raw") > 0) {
            printf("sink-test PASS: WebM raw-target NV12 encode "
                   "(container codec chosen by muxer)\n");
        } else {
            printf("sink-test FAIL: WebM raw-target encode verify\n");
            fails++;
        }
        DeleteFileW(path.c_str());
    }
    return fails;
}

// ---------------------------------------------------------------------------
// --session-test: partial topology (file source -> EVR headless + SAR null)
// through MFCreateMediaSession; --capture-test prints device enumeration.
// ---------------------------------------------------------------------------
// IStarShimRendererStats is defined at external linkage near the top of
// this file (see the comment there); only its IID lives here.
static const IID IID_IStarShimRendererStats_Test =
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x11}};

int RunCaptureTest() {
    struct Filter { const char* label; const GUID* type; };
    const Filter filters[] = {
        {"all", nullptr},
        {"video", &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID},
        {"audio", &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID},
    };
    for (const auto& filter : filters) {
        ComPtr<IMFAttributes> attributes;
        if (filter.type) {
            if (FAILED(MFCreateAttributes(attributes.ReleaseAndGetAddressOf(), 1)))
                continue;
            attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, *filter.type);
        }
        IMFActivate** activates = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFEnumDeviceSources(attributes.p, &activates, &count);
        printf("capture-test %s: MFEnumDeviceSources hr=0x%08lX count=%lu\n",
               filter.label, (unsigned long)hr, (unsigned long)count);
        for (UINT32 i = 0; i < count; i++) {
            LPWSTR name = nullptr;
            UINT32 nameLength = 0;
            activates[i]->GetAllocatedString(
                MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &nameLength);
            GUID mediaType = GUID_NULL;
            activates[i]->GetGUID(MF_DEVSOURCE_ATTRIBUTE_MEDIA_TYPE, &mediaType);
            printf("capture-test %s [%lu]: %s \"%ls\"\n", filter.label,
                   (unsigned long)i, MajorName(mediaType),
                   name ? name : L"(unnamed)");
            if (name) CoTaskMemFree(name);
            activates[i]->Release();
        }
        if (activates) CoTaskMemFree(activates);
    }
    // Screen capture source creation (shim extension device).
    ComPtr<IMFAttributes> attributes;
    if (SUCCEEDED(MFCreateAttributes(attributes.ReleaseAndGetAddressOf(), 2))) {
        attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        attributes->SetString(
            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
            L"starplayer-screen:");
        ComPtr<IMFMediaSource> source;
        HRESULT hr = MFCreateDeviceSource(attributes.p,
                                          source.ReleaseAndGetAddressOf());
        printf("capture-test screen source: hr=0x%08lX\n", (unsigned long)hr);
        if (SUCCEEDED(hr) && source) {
            ComPtr<IMFPresentationDescriptor> pd;
            if (SUCCEEDED(source->CreatePresentationDescriptor(
                    pd.ReleaseAndGetAddressOf()))) {
                DWORD streams = 0;
                pd->GetStreamDescriptorCount(&streams);
                printf("capture-test screen source: %lu stream(s)\n",
                       (unsigned long)streams);
            }
            source->Shutdown();
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// v3.1.0 slice A tests: tee nodes, sequencer source, scrubbing.
// ---------------------------------------------------------------------------
extern "C" HRESULT WINAPI MFCreateMediaEventQueue(
    IMFMediaEventQueue** ppMediaEventQueue);
// IStarShimRendererStats2 likewise (external linkage, top of file).
static const IID IID_IStarShimRendererStats2_Test =
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x12}};
static const IID IID_IMFVideoRenderer_Test =
    {0xdfdfd197, 0xa9ca, 0x43d8, {0xb3, 0x41, 0x6a, 0xf3, 0x50, 0x37, 0x92, 0xcd}};

#ifdef __MINGW32__
// IMFSequencerSource / IMFMediaSourceTopologyProvider are defined at
// external linkage near the top of this file; only their IIDs live here.
static const IID IID_IMFSequencerSource_Test =
    {0x197cd219, 0x19cb, 0x4de1, {0xa6, 0x4c, 0xac, 0xf2, 0xed, 0xcb, 0xe5, 0x9e}};
static const IID IID_IMFMediaSourceTopologyProvider_Test =
    {0x0e1d6009, 0xc9f3, 0x442d, {0x8c, 0x51, 0xa4, 0x2d, 0x2d, 0x49, 0x45, 0x2f}};
extern "C" HRESULT WINAPI MFCreateSequencerSource(
    IUnknown* pReserved, IMFSequencerSource** ppSequencerSource);
#else
static const IID IID_IMFSequencerSource_Test = IID_IMFSequencerSource;
static const IID IID_IMFMediaSourceTopologyProvider_Test =
    IID_IMFMediaSourceTopologyProvider;
#endif

bool OpenMediaSource(const wchar_t* url, ComPtr<IMFMediaSource>& source,
                     ComPtr<IMFPresentationDescriptor>& pd) {
    ComPtr<IMFSourceResolver> resolver;
    if (FAILED(MFCreateSourceResolver(resolver.ReleaseAndGetAddressOf())))
        return false;
    MF_OBJECT_TYPE objectType = MF_OBJECT_MEDIASOURCE;
    ComPtr<IUnknown> object;
    if (FAILED(resolver->CreateObjectFromURL(
            url, MF_RESOLUTION_MEDIASOURCE, nullptr, &objectType,
            object.ReleaseAndGetAddressOf())) || !object)
        return false;
    if (FAILED(object->QueryInterface(
            IID_IMFMediaSource, (void**)source.ReleaseAndGetAddressOf())))
        return false;
    return SUCCEEDED(source->CreatePresentationDescriptor(
        pd.ReleaseAndGetAddressOf()));
}

// Build a partial playback topology: video -> EVR (+ optional tee to an
// archive sink), audio -> SAR. Renderer activates are supplied by the
// caller so sequencer segments can reuse the same renderer sinks.
HRESULT BuildAvTopology(IMFMediaSource* source,
                        IMFPresentationDescriptor* pd,
                        IMFActivate* evrActivate, IMFActivate* sarActivate,
                        IUnknown* archiveSink, bool teeVideo,
                        IMFTopology** ppTopology) {
    ComPtr<IMFTopology> topology;
    HRESULT hr = MFCreateTopology(topology.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    DWORD streamCount = 0;
    pd->GetStreamDescriptorCount(&streamCount);
    int branches = 0;
    for (DWORD i = 0; i < streamCount; i++) {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        if (FAILED(pd->GetStreamDescriptorByIndex(
                i, &selected, sd.ReleaseAndGetAddressOf())) || !selected)
            continue;
        ComPtr<IMFMediaTypeHandler> handler;
        ComPtr<IMFMediaType> nativeType;
        if (FAILED(sd->GetMediaTypeHandler(handler.ReleaseAndGetAddressOf())) ||
            FAILED(handler->GetMediaTypeByIndex(
                0, nativeType.ReleaseAndGetAddressOf())))
            continue;
        GUID major = GUID_NULL;
        nativeType->GetGUID(MF_MT_MAJOR_TYPE, &major);
        bool video = IsEqualGUID(major, MFMediaType_Video) != FALSE;
        if (!video && !IsEqualGUID(major, MFMediaType_Audio)) continue;

        ComPtr<IMFTopologyNode> sourceNode;
        hr = MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE,
                                  sourceNode.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        sourceNode->SetUnknown(MF_TOPONODE_SOURCE, source);
        sourceNode->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, pd);
        sourceNode->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, sd.p);
        hr = topology->AddNode(sourceNode.p);
        if (FAILED(hr)) return hr;

        auto addOutput = [&](IUnknown* object,
                             ComPtr<IMFTopologyNode>& outputNode) -> HRESULT {
            HRESULT h = MFCreateTopologyNode(
                MF_TOPOLOGY_OUTPUT_NODE, outputNode.ReleaseAndGetAddressOf());
            if (SUCCEEDED(h)) h = outputNode->SetObject(object);
            if (SUCCEEDED(h)) h = topology->AddNode(outputNode.p);
            return h;
        };
        if (video && teeVideo && archiveSink) {
            ComPtr<IMFTopologyNode> teeNode, evrNode, archiveNode;
            hr = MFCreateTopologyNode(MF_TOPOLOGY_TEE_NODE,
                                      teeNode.ReleaseAndGetAddressOf());
            if (SUCCEEDED(hr)) hr = topology->AddNode(teeNode.p);
            if (SUCCEEDED(hr)) hr = addOutput(evrActivate, evrNode);
            if (SUCCEEDED(hr)) hr = addOutput(archiveSink, archiveNode);
            if (SUCCEEDED(hr)) hr = sourceNode->ConnectOutput(0, teeNode.p, 0);
            if (SUCCEEDED(hr)) hr = teeNode->ConnectOutput(0, evrNode.p, 0);
            if (SUCCEEDED(hr)) hr = teeNode->ConnectOutput(1, archiveNode.p, 0);
            if (FAILED(hr)) return hr;
        } else {
            ComPtr<IMFTopologyNode> outputNode;
            hr = addOutput(video ? (IUnknown*)evrActivate
                                 : (IUnknown*)sarActivate, outputNode);
            if (SUCCEEDED(hr))
                hr = sourceNode->ConnectOutput(0, outputNode.p, 0);
            if (FAILED(hr)) return hr;
        }
        branches++;
    }
    if (branches == 0) return MF_E_INVALIDREQUEST;
    *ppTopology = topology.p;
    topology.p->AddRef();
    return S_OK;
}

struct RendererInfo {
    ComPtr<IStarShimRendererStats2> stats;
    bool video = false;
};
// Collect renderer stats from the session's full topology; also counts
// node types when the count pointers are non-null.
int CollectRenderers(IMFMediaSession* session, RendererInfo* out, int maxOut,
                     int* teeNodes = nullptr, int* transformNodes = nullptr) {
    ComPtr<IMFTopology> full;
    if (FAILED(session->GetFullTopology(MFSESSION_GETFULLTOPOLOGY_CURRENT, 0,
                                        full.ReleaseAndGetAddressOf())))
        return 0;
    WORD nodes = 0;
    full->GetNodeCount(&nodes);
    int count = 0, tees = 0, transforms = 0;
    for (WORD i = 0; i < nodes; i++) {
        ComPtr<IMFTopologyNode> node;
        if (FAILED(full->GetNode(i, node.ReleaseAndGetAddressOf()))) continue;
        MF_TOPOLOGY_TYPE nodeType = MF_TOPOLOGY_MAX;
        node->GetNodeType(&nodeType);
        if (nodeType == MF_TOPOLOGY_TEE_NODE) tees++;
        if (nodeType == MF_TOPOLOGY_TRANSFORM_NODE) transforms++;
        if (nodeType != MF_TOPOLOGY_OUTPUT_NODE || count >= maxOut) continue;
        ComPtr<IUnknown> object;
        if (FAILED(node->GetObject(object.ReleaseAndGetAddressOf())) || !object)
            continue;
        ComPtr<IStarShimRendererStats2> stats;
        if (FAILED(object->QueryInterface(
                IID_IStarShimRendererStats2_Test,
                (void**)stats.ReleaseAndGetAddressOf())))
            continue;
        ComPtr<IUnknown> videoRenderer;
        out[count].video = SUCCEEDED(object->QueryInterface(
            IID_IMFVideoRenderer_Test,
            (void**)videoRenderer.ReleaseAndGetAddressOf()));
        out[count].stats = stats;
        count++;
    }
    if (teeNodes) *teeNodes = tees;
    if (transformNodes) *transformNodes = transforms;
    return count;
}

// Drain session events for up to timeoutMs, invoking handler per event;
// returns early when handler returns true.
bool DrainSessionEvents(IMFMediaSession* session, DWORD timeoutMs,
                        const std::function<bool(MediaEventType,
                                                 IMFMediaEvent*)>& handler) {
    DWORD deadline = GetTickCount() + timeoutMs;
    while (GetTickCount() < deadline) {
        ComPtr<IMFMediaEvent> event;
        if (FAILED(session->GetEvent(MF_EVENT_FLAG_NO_WAIT,
                                     event.ReleaseAndGetAddressOf()))) {
            Sleep(10);
            continue;
        }
        MediaEventType type = MEUnknown;
        event->GetType(&type);
        if (handler(type, event.p)) return true;
    }
    return false;
}
HRESULT StartSessionAt(IMFMediaSession* session, LONGLONG pos100ns) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    pv.vt = VT_I8;
    pv.hVal.QuadPart = pos100ns;
    GUID format = GUID_NULL; // 100 ns units
    return session->Start(&format, &pv);
}

// Archive media sink for --tee-test: an IMFMediaSink wrapping
// IMFSinkWriter (NV12 -> H.264 MKV), counting written samples and
// finalizing on the end-of-segment marker. This is the kind of foreign
// sink a tee branch feeds; the shim itself exports no archive sink.
class CArchiveSink;
class CArchiveTypeHandler : public IMFMediaTypeHandler {
    LONG m_ref = 1;
    ComPtr<IMFMediaType> m_current;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualGUID(riid, IID_IUnknown) ||
            IsEqualGUID(riid, IID_IMFMediaTypeHandler)) {
            *ppv = static_cast<IMFMediaTypeHandler*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return (ULONG)InterlockedIncrement(&m_ref);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = (ULONG)InterlockedDecrement(&m_ref);
        if (n == 0) delete this;
        return n;
    }
    static bool Acceptable(IMFMediaType* type) {
        GUID major = GUID_NULL, subtype = GUID_NULL;
        if (!type || FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major)) ||
            FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)))
            return false;
        return IsEqualGUID(major, MFMediaType_Video) &&
               (IsEqualGUID(subtype, MFVideoFormat_NV12) ||
                IsEqualGUID(subtype, MFVideoFormat_RGB32));
    }
    HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(
        IMFMediaType* type, IMFMediaType** ppType) override {
        if (ppType) *ppType = nullptr;
        return Acceptable(type) ? S_OK : MF_E_INVALIDMEDIATYPE;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeCount(DWORD* count) override {
        if (!count) return E_POINTER;
        *count = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeByIndex(DWORD index,
                                                  IMFMediaType** ppType) override {
        if (!ppType) return E_POINTER;
        if (index != 0) return MF_E_NO_MORE_TYPES;
        ComPtr<IMFMediaType> type = MakeVideoType(MFVideoFormat_NV12, 0, 0, 30, 1);
        *ppType = type.p;
        if (*ppType) (*ppType)->AddRef();
        return *ppType ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE SetCurrentMediaType(IMFMediaType* type) override {
        if (!Acceptable(type)) return MF_E_INVALIDMEDIATYPE;
        ComPtr<IMFMediaType> clone;
        HRESULT hr = MFCreateMediaType(clone.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        type->CopyAllItems(clone.p);
        m_current = clone;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(IMFMediaType** ppType) override {
        if (!ppType) return E_POINTER;
        if (!m_current) return MF_E_NOT_INITIALIZED;
        *ppType = m_current.p;
        (*ppType)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMajorType(GUID* major) override {
        if (!major) return E_POINTER;
        *major = MFMediaType_Video;
        return S_OK;
    }
    IMFMediaType* Current() { return m_current.p; }
};

class CArchiveStreamSink : public IMFStreamSink {
    LONG m_ref = 1;
    CArchiveSink* m_sink; // weak; sink owns this stream sink
    ComPtr<IMFMediaEventQueue> m_queue;
    ComPtr<CArchiveTypeHandler> m_handler;
public:
    explicit CArchiveStreamSink(CArchiveSink* sink) : m_sink(sink) {
        MFCreateMediaEventQueue(m_queue.ReleaseAndGetAddressOf());
        m_handler = ComPtr<CArchiveTypeHandler>(new CArchiveTypeHandler());
    }
    CArchiveTypeHandler* Handler() { return m_handler.p; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualGUID(riid, IID_IUnknown) ||
            IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
            IsEqualGUID(riid, IID_IMFStreamSink)) {
            *ppv = static_cast<IMFStreamSink*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return (ULONG)InterlockedIncrement(&m_ref);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = (ULONG)InterlockedDecrement(&m_ref);
        if (n == 0) delete this;
        return n;
    }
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
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType type, REFGUID extended,
                                         HRESULT status,
                                         const PROPVARIANT* value) override {
        return m_queue->QueueEventParamVar(type, extended, status, value);
    }
    HRESULT STDMETHODCALLTYPE GetMediaSink(IMFMediaSink** ppSink) override;
    HRESULT STDMETHODCALLTYPE GetIdentifier(DWORD* id) override {
        if (!id) return E_POINTER;
        *id = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMediaTypeHandler(
        IMFMediaTypeHandler** ppHandler) override {
        if (!ppHandler) return E_POINTER;
        *ppHandler = m_handler.p;
        (*ppHandler)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessSample(IMFSample* sample) override;
    HRESULT STDMETHODCALLTYPE PlaceMarker(MFSTREAMSINK_MARKER_TYPE type,
                                          const PROPVARIANT*,
                                          const PROPVARIANT*) override;
    HRESULT STDMETHODCALLTYPE Flush() override { return S_OK; }
};

class CArchiveSink : public IMFMediaSink {
    LONG m_ref = 1;
    std::wstring m_path;
    ComPtr<CArchiveStreamSink> m_streamSink;
    ComPtr<IMFSinkWriter> m_writer;
    DWORD m_streamIndex = 0;
    bool m_finalized = false;
    std::mutex m_lock;
public:
    std::atomic<UINT64> written{0};
    explicit CArchiveSink(std::wstring path) : m_path(std::move(path)) {
        m_streamSink = ComPtr<CArchiveStreamSink>(new CArchiveStreamSink(this));
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualGUID(riid, IID_IUnknown) ||
            IsEqualGUID(riid, IID_IMFMediaSink)) {
            *ppv = static_cast<IMFMediaSink*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return (ULONG)InterlockedIncrement(&m_ref);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = (ULONG)InterlockedDecrement(&m_ref);
        if (n == 0) delete this;
        return n;
    }
    HRESULT Write(IMFSample* sample) {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_finalized) return MF_E_INVALIDREQUEST;
        if (!m_writer) {
            IMFMediaType* input = m_streamSink->Handler()->Current();
            if (!input) return MF_E_NOT_INITIALIZED;
            UINT64 frameSize = 0, frameRate = 0;
            input->GetUINT64(MF_MT_FRAME_SIZE, &frameSize);
            input->GetUINT64(MF_MT_FRAME_RATE, &frameRate);
            UINT32 w = (UINT32)(frameSize >> 32), h = (UINT32)frameSize;
            UINT32 fpsNum = (UINT32)(frameRate >> 32);
            UINT32 fpsDen = (UINT32)frameRate;
            if (!w) w = 640;
            if (!h) h = 360;
            if (!fpsNum || !fpsDen) { fpsNum = 30; fpsDen = 1; }
            HRESULT hr = MFCreateSinkWriterFromURL(
                m_path.c_str(), nullptr, nullptr,
                m_writer.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
            ComPtr<IMFMediaType> target =
                MakeVideoType(FourccGuid('H', '2', '6', '4'), w, h, fpsNum, fpsDen);
            target->SetUINT32(MF_MT_AVG_BITRATE, 2000000);
            hr = m_writer->AddStream(target.p, &m_streamIndex);
            if (SUCCEEDED(hr))
                hr = m_writer->SetInputMediaType(m_streamIndex, input, nullptr);
            if (SUCCEEDED(hr)) hr = m_writer->BeginWriting();
            if (FAILED(hr)) return hr;
        }
        HRESULT hr = m_writer->WriteSample(m_streamIndex, sample);
        if (SUCCEEDED(hr)) written++;
        return hr;
    }
    HRESULT Finalize() {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_finalized) return S_OK;
        m_finalized = true;
        if (m_writer) return m_writer->Finalize();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* characteristics) override {
        if (!characteristics) return E_POINTER;
        *characteristics = MEDIASINK_FIXED_STREAMS;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddStreamSink(DWORD, IMFMediaType*,
                                            IMFStreamSink** ppStreamSink) override {
        return GetStreamSinkByIndex(0, ppStreamSink);
    }
    HRESULT STDMETHODCALLTYPE RemoveStreamSink(DWORD) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkCount(DWORD* count) override {
        if (!count) return E_POINTER;
        *count = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkByIndex(
        DWORD index, IMFStreamSink** ppStreamSink) override {
        if (!ppStreamSink) return E_POINTER;
        if (index != 0) return MF_E_INVALIDSTREAMNUMBER;
        *ppStreamSink = m_streamSink.p;
        (*ppStreamSink)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkById(
        DWORD id, IMFStreamSink** ppStreamSink) override {
        return GetStreamSinkByIndex(id, ppStreamSink);
    }
    HRESULT STDMETHODCALLTYPE SetPresentationClock(IMFPresentationClock*) override {
        return S_OK; // archive sink is not clock-paced
    }
    HRESULT STDMETHODCALLTYPE GetPresentationClock(
        IMFPresentationClock** ppClock) override {
        if (!ppClock) return E_POINTER;
        *ppClock = nullptr;
        return MF_E_NOT_INITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override { return Finalize(); }
};
HRESULT STDMETHODCALLTYPE CArchiveStreamSink::GetMediaSink(
    IMFMediaSink** ppSink) {
    if (!ppSink) return E_POINTER;
    *ppSink = static_cast<IMFMediaSink*>(m_sink);
    (*ppSink)->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CArchiveStreamSink::ProcessSample(IMFSample* sample) {
    if (!sample) return E_POINTER;
    return m_sink->Write(sample);
}
HRESULT STDMETHODCALLTYPE CArchiveStreamSink::PlaceMarker(
    MFSTREAMSINK_MARKER_TYPE type, const PROPVARIANT*, const PROPVARIANT*) {
    if (type == MFSTREAMSINK_MARKER_ENDOFSEGMENT) return m_sink->Finalize();
    return S_OK;
}

int RunTeeTest(const wchar_t* url) {
    int fails = 0;
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFPresentationDescriptor> pd;
    if (!OpenMediaSource(url, source, pd)) {
        printf("tee-test FAIL: open source\n");
        return 1;
    }
    ComPtr<IMFActivate> evrActivate, sarActivate;
    MFCreateVideoRendererActivate(nullptr, evrActivate.ReleaseAndGetAddressOf());
    MFCreateAudioRendererActivate(sarActivate.ReleaseAndGetAddressOf());
    std::wstring mkvPath = SinkTestPath(url, L"_tee.mkv");
    DeleteFileW(mkvPath.c_str());
    ComPtr<CArchiveSink> archive(new CArchiveSink(mkvPath));
    ComPtr<IMFTopology> topology;
    HRESULT hr = BuildAvTopology(source.p, pd.p, evrActivate.p, sarActivate.p,
                                 static_cast<IMFMediaSink*>(archive.p), true,
                                 topology.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("tee-test FAIL: build topology 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    ComPtr<IMFMediaSession> session;
    hr = MFCreateMediaSession(nullptr, session.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = session->SetTopology(0, topology.p);
    if (FAILED(hr)) {
        printf("tee-test FAIL: SetTopology 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    RendererInfo renderers[8];
    int teeNodes = 0, transformNodes = 0;
    int rendererCount = CollectRenderers(session.p, renderers, 8, &teeNodes,
                                         &transformNodes);
    printf("tee-test full topology: %d tee, %d transform node(s), %d "
           "renderer(s)\n", teeNodes, transformNodes, rendererCount);
    if (teeNodes != 1) { printf("tee-test FAIL: tee node missing\n"); fails++; }
    hr = StartSessionAt(session.p, 0);
    if (FAILED(hr)) {
        printf("tee-test FAIL: Start 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    bool sawEnded = DrainSessionEvents(
        session.p, 90000, [](MediaEventType type, IMFMediaEvent*) {
            printf("tee-test event: %d\n", (int)type);
            return type == MESessionEnded;
        });
    if (!sawEnded) { printf("tee-test FAIL: no MESessionEnded\n"); fails++; }
    // Let the EVR present its queued tail frames.
    UINT64 videoPresented = 0, audioPresented = 0;
    for (int wait = 0; wait < 40; wait++) {
        UINT64 before = videoPresented;
        videoPresented = audioPresented = 0;
        for (int i = 0; i < rendererCount; i++) {
            UINT64 presented = renderers[i].stats->GetPresentedCount();
            if (renderers[i].video) videoPresented += presented;
            else audioPresented += presented;
        }
        if (wait > 0 && videoPresented == before) break;
        Sleep(250);
    }
    UINT64 sinkWritten = archive->written.load();
    printf("tee-test presented: video=%llu audio=%llu archive-sink=%llu\n",
           (unsigned long long)videoPresented,
           (unsigned long long)audioPresented,
           (unsigned long long)sinkWritten);
    if (videoPresented < 100) {
        printf("tee-test FAIL: video presented < 100\n"); fails++;
    }
    if (sinkWritten < videoPresented || sinkWritten < 100) {
        printf("tee-test FAIL: archive sink samples < presented\n"); fails++;
    }
    session->Stop();
    session->Close();
    session->Shutdown();
    source->Shutdown();
    int reopened = VerifyWrittenFile(mkvPath.c_str(), "tee-mkv");
    printf("tee-test mkv re-opened samples=%d\n", reopened);
    if (reopened < 100) {
        printf("tee-test FAIL: MKV re-open samples < 100\n"); fails++;
    }
    DeleteFileW(mkvPath.c_str());
    printf("tee-test %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails;
}

int RunSequencerTest(const wchar_t* url) {
    int fails = 0;
    ComPtr<IMFMediaSource> source1, source2;
    ComPtr<IMFPresentationDescriptor> pd1, pd2;
    if (!OpenMediaSource(url, source1, pd1) ||
        !OpenMediaSource(url, source2, pd2)) {
        printf("sequencer-test FAIL: open sources\n");
        return 1;
    }
    // Same renderer activates for both segments: sinks are reused across
    // the transition and presented counts accumulate.
    ComPtr<IMFActivate> evrActivate, sarActivate;
    MFCreateVideoRendererActivate(nullptr, evrActivate.ReleaseAndGetAddressOf());
    MFCreateAudioRendererActivate(sarActivate.ReleaseAndGetAddressOf());
    ComPtr<IMFTopology> topo1, topo2, topo2b;
    HRESULT hr = BuildAvTopology(source1.p, pd1.p, evrActivate.p,
                                 sarActivate.p, nullptr, false,
                                 topo1.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr))
        hr = BuildAvTopology(source2.p, pd2.p, evrActivate.p, sarActivate.p,
                             nullptr, false, topo2.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr))
        hr = BuildAvTopology(source2.p, pd2.p, evrActivate.p, sarActivate.p,
                             nullptr, false, topo2b.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("sequencer-test FAIL: build topologies 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    ComPtr<IMFSequencerSource> sequencer;
    hr = MFCreateSequencerSource(nullptr, sequencer.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !sequencer) {
        printf("sequencer-test FAIL: MFCreateSequencerSource 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    DWORD id1 = 0, id2 = 0;
    hr = sequencer->AppendTopology(topo1.p, 0, &id1);
    if (SUCCEEDED(hr))
        hr = sequencer->AppendTopology(topo2.p, SequencerTopologyFlags_Last,
                                       &id2);
    printf("sequencer-test segments: id1=%lu id2=%lu append hr=0x%08lX\n",
           (unsigned long)id1, (unsigned long)id2, (unsigned long)hr);
    if (FAILED(hr) || !id1 || !id2 || id1 == id2) fails++;
    // Exercise UpdateTopology / GetPresentationContext / DeleteTopology.
    hr = sequencer->UpdateTopology(id2, topo2b.p);
    if (FAILED(hr)) {
        printf("sequencer-test FAIL: UpdateTopology 0x%08lX\n",
               (unsigned long)hr);
        fails++;
    }
    DWORD contextId = 0;
    ComPtr<IMFTopology> contextTopo;
    hr = sequencer->GetPresentationContext(
        pd1.p, &contextId, contextTopo.ReleaseAndGetAddressOf());
    printf("sequencer-test presentation context: id=%lu hr=0x%08lX\n",
           (unsigned long)contextId, (unsigned long)hr);
    if (FAILED(hr) || contextId != id1) fails++;
    if (SUCCEEDED(sequencer->DeleteTopology(9999))) {
        printf("sequencer-test FAIL: DeleteTopology(bogus) succeeded\n");
        fails++;
    }
    ComPtr<IMFMediaSource> sequencerAsSource;
    if (FAILED(sequencer->QueryInterface(
            IID_IMFMediaSource,
            (void**)sequencerAsSource.ReleaseAndGetAddressOf()))) {
        printf("sequencer-test FAIL: sequencer is not IMFMediaSource\n");
        fails++;
    }
    ComPtr<IMFMediaSourceTopologyProvider> provider;
    hr = sequencer->QueryInterface(
        IID_IMFMediaSourceTopologyProvider_Test,
        (void**)provider.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("sequencer-test FAIL: no topology provider 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    ComPtr<IMFTopology> firstTopo;
    hr = provider->GetMediaSourceTopology(
        pd1.p, firstTopo.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("sequencer-test FAIL: GetMediaSourceTopology 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    ComPtr<IMFMediaSession> session;
    hr = MFCreateMediaSession(nullptr, session.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = session->SetTopology(0, firstTopo.p);
    if (FAILED(hr)) {
        printf("sequencer-test FAIL: SetTopology 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    RendererInfo renderers[8];
    int rendererCount = CollectRenderers(session.p, renderers, 8);
    hr = StartSessionAt(session.p, 0);
    if (FAILED(hr)) {
        printf("sequencer-test FAIL: Start 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    int startedCount = 0, newPresentationCount = 0;
    int statusStarted = 0, statusEnded = 0;
    bool sawEnded = DrainSessionEvents(
        session.p, 120000,
        [&](MediaEventType type, IMFMediaEvent* event) {
            printf("sequencer-test event: %d\n", (int)type);
            if (type == MESessionStarted) startedCount++;
            if (type == MESessionTopologyStatus) {
                PROPVARIANT pv; PropVariantInit(&pv);
                if (SUCCEEDED(event->GetValue(&pv)) && pv.vt == VT_UI4) {
                    printf("sequencer-test topology status: %lu\n",
                           (unsigned long)pv.ulVal);
                    if (pv.ulVal == 200) statusStarted++;
                    if (pv.ulVal == 500) statusEnded++;
                }
                PropVariantClear(&pv);
            }
            if (type == MENewPresentation) {
                newPresentationCount++;
                PROPVARIANT pv; PropVariantInit(&pv);
                if (SUCCEEDED(event->GetValue(&pv)) && pv.vt == VT_UNKNOWN &&
                    pv.punkVal) {
                    ComPtr<IMFPresentationDescriptor> nextPd;
                    if (SUCCEEDED(pv.punkVal->QueryInterface(
                            IID_IMFPresentationDescriptor,
                            (void**)nextPd.ReleaseAndGetAddressOf()))) {
                        ComPtr<IMFTopology> nextTopo;
                        HRESULT h = provider->GetMediaSourceTopology(
                            nextPd.p, nextTopo.ReleaseAndGetAddressOf());
                        if (SUCCEEDED(h))
                            h = session->SetTopology(0, nextTopo.p);
                        printf("sequencer-test queued next segment "
                               "hr=0x%08lX\n", (unsigned long)h);
                        if (FAILED(h)) fails++;
                    }
                }
                PropVariantClear(&pv);
            }
            if (type == MEError) fails++;
            return type == MESessionEnded;
        });
    if (!sawEnded) {
        printf("sequencer-test FAIL: no MESessionEnded\n"); fails++;
    }
    UINT64 videoPresented = 0, audioPresented = 0;
    for (int wait = 0; wait < 40; wait++) {
        UINT64 before = videoPresented;
        videoPresented = audioPresented = 0;
        for (int i = 0; i < rendererCount; i++) {
            UINT64 presented = renderers[i].stats->GetPresentedCount();
            if (renderers[i].video) videoPresented += presented;
            else audioPresented += presented;
        }
        if (wait > 0 && videoPresented == before) break;
        Sleep(250);
    }
    printf("sequencer-test started=%d newPresentation=%d statusStarted=%d "
           "statusEnded=%d presented: video=%llu audio=%llu\n",
           startedCount, newPresentationCount, statusStarted, statusEnded,
           (unsigned long long)videoPresented,
           (unsigned long long)audioPresented);
    if (startedCount < 2) {
        printf("sequencer-test FAIL: MESessionStarted < 2\n"); fails++;
    }
    if (newPresentationCount < 1) {
        printf("sequencer-test FAIL: no MENewPresentation\n"); fails++;
    }
    if (statusStarted < 2 || statusEnded < 1) {
        printf("sequencer-test FAIL: topology status per segment missing\n");
        fails++;
    }
    // Two 5 s clips: roughly twice the single-clip presented counts
    // (session-test: ~140 video / ~212 audio).
    if (videoPresented < 220) {
        printf("sequencer-test FAIL: video presented < 220 (two clips)\n");
        fails++;
    }
    if (audioPresented < 340) {
        printf("sequencer-test FAIL: audio presented < 340 (two clips)\n");
        fails++;
    }
    session->Stop();
    session->Close();
    session->Shutdown();
    if (sequencerAsSource) sequencerAsSource->Shutdown();
    printf("sequencer-test %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails;
}

int RunScrubTest(const wchar_t* url) {
    int fails = 0;
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFPresentationDescriptor> pd;
    if (!OpenMediaSource(url, source, pd)) {
        printf("scrub-test FAIL: open source\n");
        return 1;
    }
    UINT64 duration = 0;
    pd->GetUINT64(MF_PD_DURATION, &duration);
    printf("scrub-test duration: %.3f s\n", (double)duration / 10000000.0);
    ComPtr<IMFActivate> evrActivate, sarActivate;
    MFCreateVideoRendererActivate(nullptr, evrActivate.ReleaseAndGetAddressOf());
    MFCreateAudioRendererActivate(sarActivate.ReleaseAndGetAddressOf());
    ComPtr<IMFTopology> topology;
    HRESULT hr = BuildAvTopology(source.p, pd.p, evrActivate.p, sarActivate.p,
                                 nullptr, false,
                                 topology.ReleaseAndGetAddressOf());
    ComPtr<IMFMediaSession> session;
    if (SUCCEEDED(hr))
        hr = MFCreateMediaSession(nullptr, session.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = session->SetTopology(0, topology.p);
    if (FAILED(hr)) {
        printf("scrub-test FAIL: setup 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    RendererInfo renderers[8];
    int rendererCount = CollectRenderers(session.p, renderers, 8);
    IStarShimRendererStats2* videoStats = nullptr;
    for (int i = 0; i < rendererCount; i++)
        if (renderers[i].video) videoStats = renderers[i].stats.p;
    if (!videoStats) {
        printf("scrub-test FAIL: no video renderer stats\n");
        return 1;
    }
    ComPtr<IMFRateControl> rateControl;
    ComPtr<IMFRateSupport> rateSupport;
    hr = MFGetService(session.p, MF_RATE_CONTROL_SERVICE, IID_IMFRateControl,
                      (void**)rateControl.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr))
        hr = MFGetService(session.p, MF_RATE_CONTROL_SERVICE,
                          IID_IMFRateSupport,
                          (void**)rateSupport.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("scrub-test FAIL: rate service 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    float nearest = 0, slowest = 0, fastest = 0;
    HRESULT hrScrub = rateSupport->IsRateSupported(TRUE, 0.0f, &nearest);
    HRESULT hrNoThin = rateSupport->IsRateSupported(FALSE, 0.0f, &nearest);
    rateSupport->GetSlowestRate(MFRATE_FORWARD, TRUE, &slowest);
    rateSupport->GetFastestRate(MFRATE_REVERSE, TRUE, &fastest);
    printf("scrub-test rate support: scrub(thin,0)=0x%08lX noThin(0)=0x%08lX "
           "slowestFwdThin=%.2f fastestReverse=%.2f\n",
           (unsigned long)hrScrub, (unsigned long)hrNoThin, slowest, fastest);
    if (FAILED(hrScrub) || SUCCEEDED(hrNoThin) || slowest != 0.0f ||
        fastest != -4.0f)
        fails++;

    hr = StartSessionAt(session.p, 0);
    if (FAILED(hr)) {
        printf("scrub-test FAIL: Start 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    // Play until some frames are presented.
    DWORD deadline = GetTickCount() + 10000;
    while (videoStats->GetPresentedCount() < 20 &&
           GetTickCount() < deadline) {
        DrainSessionEvents(session.p, 100,
                           [](MediaEventType, IMFMediaEvent*) { return false; });
    }
    printf("scrub-test playing: presented=%llu last=%.3f s\n",
           (unsigned long long)videoStats->GetPresentedCount(),
           (double)videoStats->GetLastPresentedTime() / 10000000.0);
    if (videoStats->GetPresentedCount() < 20) fails++;

    auto scrubTo = [&](LONGLONG pos, const char* label) -> bool {
        UINT64 before = videoStats->GetPresentedCount();
        HRESULT h = StartSessionAt(session.p, pos);
        if (FAILED(h)) {
            printf("scrub-test FAIL: %s Start 0x%08lX\n", label,
                   (unsigned long)h);
            return false;
        }
        bool complete = DrainSessionEvents(
            session.p, 15000, [](MediaEventType type, IMFMediaEvent*) {
                return type == MESessionScrubSampleComplete;
            });
        Sleep(250); // let the EVR present the scrub frame
        UINT64 after = videoStats->GetPresentedCount();
        double last = (double)videoStats->GetLastPresentedTime() / 10000000.0;
        printf("scrub-test %s: target=%.3f s last=%.3f s presented "
               "%llu->%llu complete=%d\n", label, (double)pos / 10000000.0,
               last, (unsigned long long)before,
               (unsigned long long)after, complete ? 1 : 0);
        return complete;
    };

    hr = rateControl->SetRate(TRUE, 0.0f);
    if (FAILED(hr)) {
        printf("scrub-test FAIL: SetRate(0) 0x%08lX\n", (unsigned long)hr);
        fails++;
    }
    DrainSessionEvents(session.p, 200,
                       [](MediaEventType, IMFMediaEvent*) { return false; });
    LONGLONG midpoint = duration ? (LONGLONG)(duration / 2) : 25000000;
    if (!scrubTo(midpoint, "seek-midpoint")) fails++;
    double lastMid = (double)videoStats->GetLastPresentedTime() / 10000000.0;
    double midSec = (double)midpoint / 10000000.0;
    if (lastMid < midSec - 0.25 || lastMid > midSec + 0.25) {
        printf("scrub-test FAIL: midpoint timestamp jump inaccurate\n");
        fails++;
    }
    const LONGLONG frameDur = 10000000 / 30;
    for (int i = 1; i <= 3; i++)
        if (!scrubTo(midpoint + i * frameDur, "scrub-fwd-step")) fails++;
    double lastFwd = (double)videoStats->GetLastPresentedTime() / 10000000.0;
    for (int i = 2; i >= 0; i--)
        if (!scrubTo(midpoint + i * frameDur, "scrub-back-step")) fails++;
    double lastBack = (double)videoStats->GetLastPresentedTime() / 10000000.0;
    printf("scrub-test steps: fwd last=%.3f back last=%.3f\n", lastFwd,
           lastBack);
    if (!(lastBack < lastFwd - 0.05)) {
        printf("scrub-test FAIL: scrub-back did not move timestamp back\n");
        fails++;
    }
    // Reverse stepping (seek-back + frame cache).
    double beforeReverse = lastBack;
    hr = rateControl->SetRate(TRUE, -2.0f);
    if (FAILED(hr)) {
        printf("scrub-test FAIL: SetRate(-2) 0x%08lX\n", (unsigned long)hr);
        fails++;
    }
    DrainSessionEvents(session.p, 2000,
                       [](MediaEventType, IMFMediaEvent*) { return false; });
    double afterReverse =
        (double)videoStats->GetLastPresentedTime() / 10000000.0;
    printf("scrub-test reverse: last %.3f -> %.3f s presented=%llu\n",
           beforeReverse, afterReverse,
           (unsigned long long)videoStats->GetPresentedCount());
    if (!(afterReverse < beforeReverse - 0.2)) {
        printf("scrub-test FAIL: reverse did not move timestamp back\n");
        fails++;
    }
    // Resume forward, then seek while playing, then thinned fast-forward.
    UINT64 beforeResume = videoStats->GetPresentedCount();
    hr = rateControl->SetRate(FALSE, 1.0f);
    if (FAILED(hr)) fails++;
    deadline = GetTickCount() + 5000;
    while (videoStats->GetPresentedCount() < beforeResume + 10 &&
           GetTickCount() < deadline)
        DrainSessionEvents(session.p, 100,
                           [](MediaEventType, IMFMediaEvent*) { return false; });
    printf("scrub-test resumed: presented %llu -> %llu last=%.3f s\n",
           (unsigned long long)beforeResume,
           (unsigned long long)videoStats->GetPresentedCount(),
           (double)videoStats->GetLastPresentedTime() / 10000000.0);
    if (videoStats->GetPresentedCount() < beforeResume + 10) fails++;

    LONGLONG seekPos = duration ? (LONGLONG)(duration * 84 / 100) : 42000000;
    hr = StartSessionAt(session.p, seekPos);
    if (FAILED(hr)) fails++;
    deadline = GetTickCount() + 5000;
    while ((double)videoStats->GetLastPresentedTime() / 10000000.0 <
               (double)seekPos / 10000000.0 - 0.2 &&
           GetTickCount() < deadline)
        DrainSessionEvents(session.p, 100,
                           [](MediaEventType, IMFMediaEvent*) { return false; });
    printf("scrub-test seek-while-playing: target=%.3f last=%.3f s\n",
           (double)seekPos / 10000000.0,
           (double)videoStats->GetLastPresentedTime() / 10000000.0);
    if ((double)videoStats->GetLastPresentedTime() / 10000000.0 <
        (double)seekPos / 10000000.0 - 0.25)
        fails++;

    hr = rateControl->SetRate(TRUE, 4.0f);
    if (FAILED(hr)) fails++;
    bool sawEnded = DrainSessionEvents(
        session.p, 30000, [](MediaEventType type, IMFMediaEvent*) {
            return type == MESessionEnded;
        });
    printf("scrub-test thin-4x ended=%d presented=%llu dropped=%llu\n",
           sawEnded ? 1 : 0,
           (unsigned long long)videoStats->GetPresentedCount(),
           (unsigned long long)videoStats->GetDroppedCount());
    if (!sawEnded) fails++;
    session->Stop();
    session->Close();
    session->Shutdown();
    source->Shutdown();
    printf("scrub-test %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails;
}

int RunSessionTest(const wchar_t* url) {
    int fails = 0;
    ComPtr<IMFSourceResolver> resolver;
    HRESULT hr = MFCreateSourceResolver(resolver.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("session-test FAIL: MFCreateSourceResolver 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    MF_OBJECT_TYPE objectType = MF_OBJECT_MEDIASOURCE;
    ComPtr<IUnknown> object;
    hr = resolver->CreateObjectFromURL(url, MF_RESOLUTION_MEDIASOURCE, nullptr,
                                       &objectType,
                                       object.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !object) {
        printf("session-test FAIL: CreateObjectFromURL 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    ComPtr<IMFMediaSource> source;
    hr = object->QueryInterface(IID_IMFMediaSource,
                                (void**)source.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("session-test FAIL: not a media source 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    ComPtr<IMFPresentationDescriptor> pd;
    hr = source->CreatePresentationDescriptor(pd.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("session-test FAIL: CreatePresentationDescriptor 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    ComPtr<IMFTopology> topology;
    hr = MFCreateTopology(topology.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("session-test FAIL: MFCreateTopology 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    DWORD streamCount = 0;
    pd->GetStreamDescriptorCount(&streamCount);
    int branches = 0;
    bool hasVideo = false;
    for (DWORD i = 0; i < streamCount; i++) {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        if (FAILED(pd->GetStreamDescriptorByIndex(
                i, &selected, sd.ReleaseAndGetAddressOf())) || !selected)
            continue;
        ComPtr<IMFMediaTypeHandler> handler;
        ComPtr<IMFMediaType> nativeType;
        if (FAILED(sd->GetMediaTypeHandler(handler.ReleaseAndGetAddressOf())) ||
            FAILED(handler->GetMediaTypeByIndex(
                0, nativeType.ReleaseAndGetAddressOf())))
            continue;
        GUID major = GUID_NULL;
        nativeType->GetGUID(MF_MT_MAJOR_TYPE, &major);
        bool video = IsEqualGUID(major, MFMediaType_Video) != FALSE;
        if (!video && !IsEqualGUID(major, MFMediaType_Audio)) continue;
        hasVideo = hasVideo || video;

        ComPtr<IMFTopologyNode> sourceNode;
        ComPtr<IMFTopologyNode> outputNode;
        ComPtr<IMFActivate> rendererActivate;
        hr = MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE,
                                  sourceNode.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr))
            hr = MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE,
                                      outputNode.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) {
            sourceNode->SetUnknown(MF_TOPONODE_SOURCE, source.p);
            sourceNode->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, pd.p);
            sourceNode->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, sd.p);
            hr = video ? MFCreateVideoRendererActivate(
                             nullptr, rendererActivate.ReleaseAndGetAddressOf())
                       : MFCreateAudioRendererActivate(
                             rendererActivate.ReleaseAndGetAddressOf());
        }
        if (SUCCEEDED(hr)) hr = outputNode->SetObject(rendererActivate.p);
        if (SUCCEEDED(hr)) hr = topology->AddNode(sourceNode.p);
        if (SUCCEEDED(hr)) hr = topology->AddNode(outputNode.p);
        if (SUCCEEDED(hr)) hr = sourceNode->ConnectOutput(0, outputNode.p, 0);
        if (FAILED(hr)) {
            printf("session-test FAIL: building %s branch 0x%08lX\n",
                   video ? "video" : "audio", (unsigned long)hr);
            fails++;
            continue;
        }
        branches++;
        printf("session-test branch: %s source -> %s (partial topology)\n",
               video ? "video" : "audio", video ? "EVR headless" : "SAR");
    }
    if (branches == 0) {
        printf("session-test FAIL: no playable branches\n");
        return 1;
    }
    ComPtr<IMFMediaSession> session;
    hr = MFCreateMediaSession(nullptr, session.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("session-test FAIL: MFCreateMediaSession 0x%08lX\n",
               (unsigned long)hr);
        return 1;
    }
    hr = session->SetTopology(0, topology.p);
    if (FAILED(hr)) {
        printf("session-test FAIL: SetTopology 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    // Full topology should now contain inserted decoder transform node(s)
    // and activated renderer sinks with stats.
    struct RendererStats {
        ComPtr<IStarShimRendererStats> stats;
        bool video = false;
    };
    RendererStats renderers[8];
    int rendererCount = 0;
    {
        ComPtr<IMFTopology> full;
        if (SUCCEEDED(session->GetFullTopology(
                MFSESSION_GETFULLTOPOLOGY_CURRENT, 0,
                full.ReleaseAndGetAddressOf()))) {
            WORD nodes = 0;
            full->GetNodeCount(&nodes);
            int transforms = 0, outputs = 0, sources = 0;
            for (WORD i = 0; i < nodes; i++) {
                ComPtr<IMFTopologyNode> node;
                if (FAILED(full->GetNode(i, node.ReleaseAndGetAddressOf())))
                    continue;
                MF_TOPOLOGY_TYPE nodeType = MF_TOPOLOGY_MAX;
                node->GetNodeType(&nodeType);
                if (nodeType == MF_TOPOLOGY_TRANSFORM_NODE) transforms++;
                if (nodeType == MF_TOPOLOGY_SOURCESTREAM_NODE) sources++;
                if (nodeType == MF_TOPOLOGY_OUTPUT_NODE) {
                    outputs++;
                    ComPtr<IUnknown> sinkObject;
                    if (SUCCEEDED(node->GetObject(
                            sinkObject.ReleaseAndGetAddressOf())) &&
                        sinkObject && rendererCount < 8) {
                        ComPtr<IStarShimRendererStats> stats;
                        if (SUCCEEDED(sinkObject->QueryInterface(
                                IID_IStarShimRendererStats_Test,
                                (void**)stats.ReleaseAndGetAddressOf()))) {
                            renderers[rendererCount].stats = stats;
                            rendererCount++;
                        }
                    }
                }
            }
            printf("session-test full topology: %d source, %d transform, "
                   "%d output node(s)\n", sources, transforms, outputs);
            if (transforms == 0) {
                printf("session-test FAIL: no decoder transform inserted\n");
                fails++;
            }
        } else {
            printf("session-test FAIL: GetFullTopology\n");
            fails++;
        }
    }
    PROPVARIANT start;
    PropVariantInit(&start);
    start.vt = VT_I8;
    start.hVal.QuadPart = 0;
    hr = session->Start(nullptr, &start);
    if (FAILED(hr)) {
        printf("session-test FAIL: Start 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    bool sawTopologySet = false, sawStarted = false, sawEnded = false;
    DWORD deadline = GetTickCount() + 90000;
    while (GetTickCount() < deadline && !sawEnded) {
        ComPtr<IMFMediaEvent> event;
        hr = session->GetEvent(MF_EVENT_FLAG_NO_WAIT,
                               event.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            Sleep(10);
            continue;
        }
        MediaEventType type = MEUnknown;
        event->GetType(&type);
        HRESULT status = S_OK;
        event->GetStatus(&status);
        printf("session-test event: %d status=0x%08lX\n", (int)type,
               (unsigned long)status);
        if (type == MESessionTopologySet) sawTopologySet = true;
        if (type == MESessionStarted) sawStarted = true;
        if (type == MESessionEnded) sawEnded = true;
        if (type == MEError) {
            printf("session-test FAIL: MEError 0x%08lX\n", (unsigned long)status);
            fails++;
            break;
        }
    }
    if (!sawTopologySet) { printf("session-test FAIL: no MESessionTopologySet\n"); fails++; }
    if (!sawStarted) { printf("session-test FAIL: no MESessionStarted\n"); fails++; }
    if (!sawEnded) { printf("session-test FAIL: no MESessionEnded (timeout)\n"); fails++; }
    UINT64 totalPresented = 0;
    for (int i = 0; i < rendererCount; i++) {
        UINT64 presented = renderers[i].stats->GetPresentedCount();
        UINT64 dropped = renderers[i].stats->GetDroppedCount();
        totalPresented += presented;
        printf("session-test renderer %d: presented=%llu dropped=%llu null=%d\n",
               i, (unsigned long long)presented, (unsigned long long)dropped,
               renderers[i].stats->IsNullRenderer() ? 1 : 0);
    }
    if (rendererCount == 0) {
        printf("session-test FAIL: no renderer stats (foreign MF?)\n");
        fails++;
    } else if (totalPresented == 0) {
        printf("session-test FAIL: presented frames = 0\n");
        fails++;
    }
    (void)hasVideo;
    session->Stop();
    session->Close();
    session->Shutdown();
    source->Shutdown();
    printf("session-test %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        printf("usage: shim_test <media-file-or-url> [max-samples] [--decode]\n");
        return 1;
    }
    const wchar_t* url = argv[1];
    int maxSamples = 20;
    bool decode = false;
    bool sinkTest = false;
    bool sessionTest = false;
    bool captureTest = false;
    bool teeTest = false;
    bool sequencerTest = false;
    bool scrubTest = false;
    for (int i = 2; i < argc; i++) {
        if (wcscmp(argv[i], L"--decode") == 0) decode = true;
        else if (wcscmp(argv[i], L"--sink-test") == 0) sinkTest = true;
        else if (wcscmp(argv[i], L"--session-test") == 0) sessionTest = true;
        else if (wcscmp(argv[i], L"--capture-test") == 0) captureTest = true;
        else if (wcscmp(argv[i], L"--tee-test") == 0) teeTest = true;
        else if (wcscmp(argv[i], L"--sequencer-test") == 0) sequencerTest = true;
        else if (wcscmp(argv[i], L"--scrub-test") == 0) scrubTest = true;
        else maxSamples = _wtoi(argv[i]);
    }
    if (maxSamples <= 0) maxSamples = 20;

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        printf("MFStartup failed: 0x%08lX\n", (unsigned long)hr);
        return 1;
    }

    if (teeTest || sequencerTest || scrubTest) {
        int sliceFails = 0;
        if (teeTest) sliceFails += RunTeeTest(url);
        if (sequencerTest) sliceFails += RunSequencerTest(url);
        if (scrubTest) sliceFails += RunScrubTest(url);
        MFShutdown();
        return sliceFails == 0 ? 0 : 1;
    }
    if (captureTest && !sessionTest) {
        int captureFails = RunCaptureTest();
        MFShutdown();
        return captureFails == 0 ? 0 : 1;
    }
    if (sessionTest) {
        int sessionFails = RunSessionTest(url);
        RunCaptureTest();
        MFShutdown();
        return sessionFails == 0 ? 0 : 1;
    }

    ComPtr<IMFSourceReader> reader;
    hr = MFCreateSourceReaderFromURL(url, nullptr, reader.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        printf("MFCreateSourceReaderFromURL failed: 0x%08lX\n", (unsigned long)hr);
        MFShutdown();
        return 1;
    }

    PROPVARIANT duration;
    PropVariantInit(&duration);
    if (SUCCEEDED(reader->GetPresentationAttribute(
            MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration)) &&
        duration.vt == VT_UI8) {
        printf("duration: %.3f s\n", (double)duration.uhVal.QuadPart / 10000000.0);
    }
    PropVariantClear(&duration);

    int streamCount = 0;
    for (DWORD i = 0;; i++) {
        ComPtr<IMFMediaType> type;
        hr = reader->GetNativeMediaType(i, 0, type.ReleaseAndGetAddressOf());
        if (FAILED(hr)) break;
        streamCount++;
        GUID major = GUID_NULL, subtype = GUID_NULL;
        type->GetGUID(MF_MT_MAJOR_TYPE, &major);
        type->GetGUID(MF_MT_SUBTYPE, &subtype);
        printf("stream %lu: %s subtype ", (unsigned long)i, MajorName(major));
        PrintSubtype(subtype);
        UINT64 frameSize = 0;
        if (SUCCEEDED(type->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)))
            printf(" %llux%llu", (unsigned long long)(frameSize >> 32),
                   (unsigned long long)(frameSize & 0xFFFFFFFF));
        UINT32 rate = 0, channels = 0;
        if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)))
            printf(" %lu Hz", (unsigned long)rate);
        if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)))
            printf(" %lu ch", (unsigned long)channels);
        printf("\n");

        if (decode) {
            ComPtr<IMFMediaType> decodeType;
            if (SUCCEEDED(MFCreateMediaType(decodeType.ReleaseAndGetAddressOf()))) {
                decodeType->SetGUID(MF_MT_MAJOR_TYPE, major);
                if (IsEqualGUID(major, MFMediaType_Video)) {
                    decodeType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
                    if (frameSize) decodeType->SetUINT64(MF_MT_FRAME_SIZE, frameSize);
                } else {
                    decodeType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                    if (rate) decodeType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
                    if (channels) decodeType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
                    decodeType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                }
                HRESULT hrDecode = reader->SetCurrentMediaType(i, nullptr, decodeType.p);
                printf("  decode type: 0x%08lX\n", (unsigned long)hrDecode);
            }
        }
    }
    if (streamCount == 0) {
        printf("no streams\n");
        MFShutdown();
        return 1;
    }

    int samples = 0;
    for (int n = 0; n < maxSamples; n++) {
        DWORD actualIndex = 0, flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(MF_SOURCE_READER_ANY_STREAM, 0, &actualIndex,
                                &flags, &timestamp, sample.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            printf("ReadSample failed: 0x%08lX\n", (unsigned long)hr);
            break;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            printf("end of stream after %d samples\n", samples);
            break;
        }
        if (!sample) continue;
        DWORD totalLength = 0;
        sample->GetTotalLength(&totalLength);
        LONGLONG sampleTime = 0, sampleDuration = 0;
        sample->GetSampleTime(&sampleTime);
        sample->GetSampleDuration(&sampleDuration);
        UINT32 cleanPoint = 0;
        sample->GetUINT32(MFSampleExtension_CleanPoint, &cleanPoint);
        printf("sample %d: stream %lu size %lu time %.3f s duration %.3f s%s\n",
               n, (unsigned long)actualIndex, (unsigned long)totalLength,
               (double)sampleTime / 10000000.0,
               (double)sampleDuration / 10000000.0,
               cleanPoint ? " keyframe" : "");
        samples++;
    }

    printf("%d samples read\n", samples);
    int sinkFails = 0;
    if (sinkTest) sinkFails = RunSinkTest(url);
    MFShutdown();
    return (samples > 0 && sinkFails == 0) ? 0 : 1;
}
