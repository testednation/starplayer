// StarPlayer MF shim smoke test. Uses ONLY the public MF headers and the
// shim DLLs' import libraries (mfplat/mf/mfreadwrite) -- no StarPlayer
// internals, no FFmpeg headers. On a machine without Media Foundation this
// exercises the app-local shim DLLs copied beside the executable; on a
// normal machine it exercises stock MF (same API surface either way).
//
// Usage: shim_test <media-file-or-url> [max-samples] [--decode]
//   default: compressed passthrough samples
//   --decode: SetCurrentMediaType to NV12 (video) / PCM (audio) first
// Exit code 0 when at least one sample was read, 1 otherwise.
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __MINGW32__
// mingw guiddef.h references GUID_NULL without declaring it.
static const GUID GUID_NULL = { 0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0} };
#endif

namespace {
template <typename T>
struct ComPtr {
    T* p = nullptr;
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
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        printf("usage: shim_test <media-file-or-url> [max-samples] [--decode]\n");
        return 1;
    }
    const wchar_t* url = argv[1];
    int maxSamples = 20;
    bool decode = false;
    for (int i = 2; i < argc; i++) {
        if (wcscmp(argv[i], L"--decode") == 0) decode = true;
        else maxSamples = _wtoi(argv[i]);
    }
    if (maxSamples <= 0) maxSamples = 20;

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        printf("MFStartup failed: 0x%08lX\n", (unsigned long)hr);
        return 1;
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
    MFShutdown();
    return samples > 0 ? 0 : 1;
}
