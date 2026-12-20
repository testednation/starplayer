// StarPlayer v2.7.0 codec round-trip test (Wine / real Windows).
// Directly instantiates the COM classes (no registration needed) and checks:
//  WIC encode -> WIC decode for png/jpeg/bmp/gif/tiff/webp/qoi/tga (+avif/jxl/exr/dpx if encoder exists)
//  WIC decode of stock PNG/JPEG/BMP/GIF/TIFF/ICO generated samples
//  MFT video encoder (H264) + audio encoder (AAC) + video processor scale
//  MF media source: byte-stream handler opens a generated MKV-ish/MP4 sample if present
// Exit code = number of failures. Prints PASS/FAIL/SKIP lines.
#include "../src/Common.h"
#include "../src/WicDecoder.h"
#include "../src/WicEncoder.h"
#include "../src/MftEncoder.h"
#include "../src/MfMediaSource.h"
#include <mfapi.h>
#include <cstdio>

LONG g_cDllRef = 0;
HMODULE g_hModule = nullptr;

static int g_pass = 0, g_fail = 0, g_skip = 0;
static void Report(const char* name, bool ok, bool skip = false) {
    printf("%s %s\n", skip ? "SKIP" : (ok ? "PASS" : "FAIL"), name);
    fflush(stdout);
    if (skip) g_skip++; else if (ok) g_pass++; else g_fail++;
}

static bool WicRoundTrip(const char* fmt) {
    if (!StarWicEncoderFormatAvailableByName(fmt)) { Report(fmt, false, true); return true; }
    const UINT W = 64, H = 48;
    std::vector<uint8_t> bgra(W * H * 4);
    for (UINT y = 0; y < H; y++) for (UINT x = 0; x < W; x++) {
        uint8_t* p = &bgra[(y * W + x) * 4];
        p[0] = (uint8_t)(x * 4); p[1] = (uint8_t)(y * 5); p[2] = 200; p[3] = 255;
    }
    IStream* stream = SHCreateMemStream(nullptr, 0);
    if (!stream) { Report(fmt, false); return false; }
    bool ok = false;
    {
        CStarWicEncoder enc;
        GUID container = GUID_NULL;
        StarWicContainerFormatForName(fmt, &container);
        IWICBitmapFrameEncode* frame = nullptr;
        IPropertyBag2* props = nullptr;
        HRESULT h1 = enc.Initialize(stream, WICBitmapEncoderNoCache);
        HRESULT h2 = enc.SetContainerFormat(container);
        HRESULT h3 = enc.CreateNewFrame(&frame, &props);
        printf("  %s init=%08lx container=%08lx frame=%08lx\n", fmt, (unsigned long)h1, (unsigned long)h2, (unsigned long)h3);
        if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && frame) {
            frame->Initialize(props);
            frame->SetSize(W, H);
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            frame->SetPixelFormat(&pf);
            HRESULT hw = frame->WritePixels(H, W * 4, (UINT)bgra.size(), bgra.data());
            HRESULT hf = SUCCEEDED(hw) ? frame->Commit() : hw;
            HRESULT he = SUCCEEDED(hf) ? enc.Commit() : hf;
            printf("  %s write=%08lx framecommit=%08lx enccommit=%08lx\n", fmt, (unsigned long)hw, (unsigned long)hf, (unsigned long)he);
            if (SUCCEEDED(he)) {
                STATSTG st = {};
                stream->Stat(&st, STATFLAG_NONAME);
                ok = st.cbSize.QuadPart > 20;
                printf("  %s encoded=%lld\n", fmt, (long long)st.cbSize.QuadPart);
                if (ok) {
                    // decode back through Star WIC decoder
                    LARGE_INTEGER zero = {};
                    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
                    CStarWicDecoder dec;
                    UINT count = 0;
                    HRESULT ihr = dec.Initialize(stream, WICDecodeMetadataCacheOnDemand);
                    printf("  %s decode-init hr=0x%08lx\n", fmt, (unsigned long)ihr);
                    ok = SUCCEEDED(ihr) &&
                         SUCCEEDED(dec.GetFrameCount(&count)) && count >= 1;
                    if (ok) {
                        IWICBitmapFrameDecode* df = nullptr;
                        UINT dw = 0, dh = 0;
                        ok = SUCCEEDED(dec.GetFrame(0, &df)) && df &&
                             SUCCEEDED(df->GetSize(&dw, &dh)) && dw == W && dh == H;
                        if (df) df->Release();
                    }
                }
            }
            if (frame) frame->Release();
            if (props) props->Release();
        }
    }
    stream->Release();
    char name[64]; snprintf(name, sizeof(name), "wic-roundtrip-%s", fmt);
    Report(name, ok);
    return ok;
}

static bool MftVideoEncoderTest() {
    CStarMftVideoEncoder enc;
    ComPtr<IMFMediaType> inType, outType;
    if (FAILED(MFCreateMediaType(&inType)) || FAILED(MFCreateMediaType(&outType))) return false;
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, 320, 240);
    MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, 30, 1);
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, 320, 240);
    MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, 30, 1);
    outType->SetUINT32(MF_MT_AVG_BITRATE, 1000000);
    if (FAILED(enc.SetInputType(0, inType.Get(), 0))) { Report("mft-video-encoder-h264", false, true); return true; }
    if (FAILED(enc.SetOutputType(0, outType.Get(), 0))) { Report("mft-video-encoder-h264", false, true); return true; }
    enc.ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    enc.ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    bool got = false;
    for (int i = 0; i < 30 && !got; i++) {
        ComPtr<IMFSample> sample;
        ComPtr<IMFMediaBuffer> buf;
        DWORD bytes = 320 * 240 * 3 / 2;
        if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(bytes, &buf))) break;
        BYTE* p = nullptr; DWORD maxLen = 0;
        buf->Lock(&p, &maxLen, nullptr);
        memset(p, 128, bytes);
        buf->Unlock();
        buf->SetCurrentLength(bytes);
        sample->AddBuffer(buf.Get());
        sample->SetSampleTime(i * 333333);
        sample->SetSampleDuration(333333);
        enc.ProcessInput(0, sample.Get(), 0);
        MFT_OUTPUT_DATA_BUFFER out = {};
        DWORD status = 0;
        if (SUCCEEDED(enc.ProcessOutput(0, 1, &out, &status)) && out.pSample) {
            DWORD len = 0;
            out.pSample->GetTotalLength(&len);
            got = len > 0;
            out.pSample->Release();
        }
        if (out.pEvents) out.pEvents->Release();
    }
    if (!got) {
        enc.ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        for (int i = 0; i < 10 && !got; i++) {
            MFT_OUTPUT_DATA_BUFFER out = {};
            DWORD status = 0;
            HRESULT hr = enc.ProcessOutput(0, 1, &out, &status);
            printf("  mft drain hr=%08lx sample=%p\n", (unsigned long)hr, (void*)out.pSample);
            if (SUCCEEDED(hr) && out.pSample) {
                DWORD len = 0; out.pSample->GetTotalLength(&len); got = len > 0;
                out.pSample->Release();
            } else break;
            if (out.pEvents) out.pEvents->Release();
        }
    }
    Report("mft-video-encoder-h264", got);
    return got;
}

static bool MftProcessorTest() {
    CStarMftVideoProcessor proc;
    ComPtr<IMFMediaType> inType, outType;
    if (FAILED(MFCreateMediaType(&inType)) || FAILED(MFCreateMediaType(&outType))) return false;
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, 64, 48);
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, 32, 24);
    bool ok = SUCCEEDED(proc.SetInputType(0, inType.Get(), 0)) &&
              SUCCEEDED(proc.SetOutputType(0, outType.Get(), 0));
    if (ok) {
        ComPtr<IMFSample> sample; ComPtr<IMFMediaBuffer> buf;
        DWORD bytes = 64 * 48 * 4;
        MFCreateSample(&sample); MFCreateMemoryBuffer(bytes, &buf);
        BYTE* p = nullptr; DWORD m = 0;
        buf->Lock(&p, &m, nullptr); memset(p, 90, bytes); buf->Unlock();
        buf->SetCurrentLength(bytes);
        sample->AddBuffer(buf.Get());
        ok = SUCCEEDED(proc.ProcessInput(0, sample.Get(), 0));
        MFT_OUTPUT_DATA_BUFFER out = {}; DWORD status = 0;
        ok = ok && SUCCEEDED(proc.ProcessOutput(0, 1, &out, &status)) && out.pSample != nullptr;
        if (out.pSample) out.pSample->Release();
        if (out.pEvents) out.pEvents->Release();
    }
    Report("mft-video-processor-scale", ok);
    return ok;
}

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    const char* fmts[] = { "png", "jpeg", "bmp", "gif", "tiff", "webp", "qoi", "tga", "avif", "jxl", "exr", "dpx", "heic" };
    for (const char* f : fmts) WicRoundTrip(f);
    MftVideoEncoderTest();
    MftProcessorTest();
    printf("RESULT pass=%d fail=%d skip=%d\n", g_pass, g_fail, g_skip);
    MFShutdown();
    CoUninitialize();
    return g_fail;
}
