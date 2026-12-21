// StarPlayer MF shim smoke test. Uses ONLY the public MF headers and the
// shim DLLs' import libraries (mfplat/mf/mfreadwrite) -- no StarPlayer
// internals, no FFmpeg headers. On a machine without Media Foundation this
// exercises the app-local shim DLLs copied beside the executable; on a
// normal machine it exercises stock MF (same API surface either way).
//
// Usage: shim_test <media-file-or-url> [max-samples] [--decode] [--sink-test]
//        [--session-test] [--capture-test]
//   --session-test: partial topology file -> EVR(headless)+SAR through
//     MFCreateMediaSession; requires MESessionStarted/Ended and presented
//     frames > 0 (shim-private renderer stats), then capture enumeration.
//   --capture-test: MFEnumDeviceSources enumeration only.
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
#include <cstdlib>

#ifdef __MINGW32__
// mingw guiddef.h references GUID_NULL without declaring it.
static const GUID GUID_NULL = { 0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0} };
#endif

namespace {
template <typename T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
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
// StarPlayer shim-private renderer stats (src/MfShim/mf_session.h):
// {9B4E2A11-7C3F-4D88-A612-3E91F0B4C811}
struct IStarShimRendererStats : IUnknown {
    virtual UINT64 STDMETHODCALLTYPE GetPresentedCount() = 0;
    virtual UINT64 STDMETHODCALLTYPE GetDroppedCount() = 0;
    virtual BOOL STDMETHODCALLTYPE IsNullRenderer() = 0;
};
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
    for (int i = 2; i < argc; i++) {
        if (wcscmp(argv[i], L"--decode") == 0) decode = true;
        else if (wcscmp(argv[i], L"--sink-test") == 0) sinkTest = true;
        else if (wcscmp(argv[i], L"--session-test") == 0) sessionTest = true;
        else if (wcscmp(argv[i], L"--capture-test") == 0) captureTest = true;
        else maxSamples = _wtoi(argv[i]);
    }
    if (maxSamples <= 0) maxSamples = 20;

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        printf("MFStartup failed: 0x%08lX\n", (unsigned long)hr);
        return 1;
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
