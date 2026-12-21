// StarPlayer v3.0.0 codec round-trip test (Wine / real Windows).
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
#include "../src/WicSvgPdf.h"
#include "../src/WicMetadataEmbed.h"
#include "../src/MftPerCodec.h"
#include "../src/MftDecoder.h"
#include "../src/MftHardware.h"
#include "../src/MfSink.h"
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


static bool SvgPdfTest() {
    const char* svg = "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='80' viewBox='0 0 100 80'>"
        "<rect x='0' y='0' width='100' height='80' fill='#ff0000'/>"
        "<circle cx='50' cy='40' r='20' fill='#0000ff'/></svg>";
    IStream* s = SHCreateMemStream((const BYTE*)svg, (UINT)strlen(svg));
    CStarWicDecoder dec; UINT count = 0; bool ok = false;
    if (s && SUCCEEDED(dec.Initialize(s, WICDecodeMetadataCacheOnDemand)) &&
        SUCCEEDED(dec.GetFrameCount(&count)) && count == 1) {
        IWICBitmapFrameDecode* f = nullptr; UINT w=0,h=0;
        if (SUCCEEDED(dec.GetFrame(0,&f)) && f && SUCCEEDED(f->GetSize(&w,&h)) && w==100 && h==80) {
            std::vector<uint8_t> px(w*h*4);
            if (SUCCEEDED(f->CopyPixels(nullptr, w*4, (UINT)px.size(), px.data()))) {
                const uint8_t* corner = &px[0];              // red rect BGRA
                const uint8_t* center = &px[((size_t)40*w+50)*4]; // blue circle
                ok = corner[2] > 200 && corner[0] < 60 && center[0] > 200 && center[2] < 60;
                printf("  svg corner BGRA=%d,%d,%d,%d center=%d,%d,%d,%d\n",
                    corner[0],corner[1],corner[2],corner[3],center[0],center[1],center[2],center[3]);
            }
        }
        if (f) f->Release();
    }
    if (s) s->Release();
    Report("wic-svg-render", ok);
    // Minimal 2-page PDF, uncompressed content streams
    std::string pdf = "%PDF-1.4\n";
    auto obj = [&](int n, const std::string& body){ pdf += std::to_string(n) + " 0 obj\n" + body + "\nendobj\n"; };
    std::string c1 = "1 0 0 rg 0 0 200 100 re f";
    std::string c2 = "0 0 1 rg 0 0 200 100 re f";
    obj(1, "<< /Type /Catalog /Pages 2 0 R >>");
    obj(2, "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>");
    obj(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 5 0 R >>");
    obj(4, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 6 0 R >>");
    obj(5, "<< /Length " + std::to_string(c1.size()) + " >>\nstream\n" + c1 + "\nendstream");
    obj(6, "<< /Length " + std::to_string(c2.size()) + " >>\nstream\n" + c2 + "\nendstream");
    pdf += "trailer << /Root 1 0 R >>\n%%EOF\n";
    std::string err;
    int pages = StarPdfPageCount((const uint8_t*)pdf.data(), pdf.size(), err);
    IStream* ps = SHCreateMemStream((const BYTE*)pdf.data(), (UINT)pdf.size());
    CStarWicDecoder pdec; UINT pc = 0; bool pok = false;
    if (ps && SUCCEEDED(pdec.Initialize(ps, WICDecodeMetadataCacheOnDemand)) &&
        SUCCEEDED(pdec.GetFrameCount(&pc)) && pc == 2 && pages == 2) {
        IWICBitmapFrameDecode* f = nullptr; UINT w=0,h=0;
        if (SUCCEEDED(pdec.GetFrame(1,&f)) && f && SUCCEEDED(f->GetSize(&w,&h))) {
            std::vector<uint8_t> px(w*h*4);
            if (SUCCEEDED(f->CopyPixels(nullptr, w*4, (UINT)px.size(), px.data())))
                pok = px[0] > 200 && px[2] < 60; // page 2 blue
        }
        if (f) f->Release();
    }
    if (ps) ps->Release();
    printf("  pdf pages=%d frames=%u\n", pages, pc);
    Report("wic-pdf-multipage-render", pok);
    return ok && pok;
}

static bool MetadataRoundTripTest() {
    // encode jpeg with metadata via query writer, decode, verify tags/blobs
    const UINT W = 32, H = 24;
    std::vector<uint8_t> bgra(W*H*4, 200);
    for (size_t i = 3; i < bgra.size(); i += 4) bgra[i] = 255;
    IStream* stream = SHCreateMemStream(nullptr, 0);
    bool ok = false;
    {
        CStarWicEncoder enc; GUID container = GUID_NULL;
        StarWicContainerFormatForName("jpeg", &container);
        IWICBitmapFrameEncode* frame = nullptr; IPropertyBag2* props = nullptr;
        IWICMetadataQueryWriter* writer = nullptr;
        if (SUCCEEDED(enc.Initialize(stream, WICBitmapEncoderNoCache)) &&
            SUCCEEDED(enc.SetContainerFormat(container)) &&
            SUCCEEDED(enc.CreateNewFrame(&frame, &props)) && frame) {
            frame->Initialize(props); frame->SetSize(W, H);
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            frame->SetPixelFormat(&pf);
            if (SUCCEEDED(frame->GetMetadataQueryWriter(&writer)) && writer) {
                PROPVARIANT v; PropVariantInit(&v); v.vt = VT_LPWSTR;
                v.pwszVal = (LPWSTR)L"StarCam"; writer->SetMetadataByName(L"Make", &v);
                v.pwszVal = (LPWSTR)L"Test Artist"; writer->SetMetadataByName(L"Artist", &v);
                writer->Release();
            }
            ok = SUCCEEDED(frame->WritePixels(H, W*4, (UINT)bgra.size(), bgra.data())) &&
                 SUCCEEDED(frame->Commit()) && SUCCEEDED(enc.Commit());
            frame->Release(); if (props) props->Release();
        }
    }
    if (ok) {
        LARGE_INTEGER zero = {}; stream->Seek(zero, STREAM_SEEK_SET, nullptr);
        CStarWicDecoder dec;
        ok = SUCCEEDED(dec.Initialize(stream, WICDecodeMetadataCacheOnDemand));
        IWICMetadataQueryReader* reader = nullptr;
        if (ok && SUCCEEDED(dec.GetMetadataQueryReader(&reader)) && reader) {
            PROPVARIANT v; PropVariantInit(&v);
            bool hasMake = SUCCEEDED(reader->GetMetadataByName(L"Make", &v)) &&
                           v.vt == VT_LPWSTR && v.pwszVal && wcscmp(v.pwszVal, L"StarCam") == 0;
            PropVariantClear(&v);
            PROPVARIANT b; PropVariantInit(&b);
            bool hasExif = SUCCEEDED(reader->GetMetadataByName(L"/app1/ifd/exif", &b)) &&
                           b.vt == VT_BLOB && b.blob.cbSize > 8;
            PropVariantClear(&b);
            printf("  metadata make=%d exif-blob=%d\n", (int)hasMake, (int)hasExif);
            ok = hasMake && hasExif;
            reader->Release();
        } else ok = false;
    }
    stream->Release();
    Report("wic-metadata-exif-roundtrip", ok);
    // PNG + WebP embed/extract at blob level
    for (const char* fmt : {"png", "webp"}) {
        IStream* s2 = SHCreateMemStream(nullptr, 0);
        bool ok2 = false;
        {
            CStarWicEncoder enc; GUID c = GUID_NULL; StarWicContainerFormatForName(fmt, &c);
            IWICBitmapFrameEncode* fr = nullptr; IPropertyBag2* pr = nullptr;
            if (SUCCEEDED(enc.Initialize(s2, WICBitmapEncoderNoCache)) && SUCCEEDED(enc.SetContainerFormat(c)) &&
                SUCCEEDED(enc.CreateNewFrame(&fr, &pr)) && fr) {
                fr->Initialize(pr); fr->SetSize(W, H);
                WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA; fr->SetPixelFormat(&pf);
                IWICMetadataQueryWriter* w2 = nullptr;
                if (SUCCEEDED(fr->GetMetadataQueryWriter(&w2)) && w2) {
                    PROPVARIANT v; PropVariantInit(&v); v.vt = VT_LPWSTR; v.pwszVal = (LPWSTR)L"StarCam";
                    w2->SetMetadataByName(L"Make", &v); w2->Release();
                }
                ok2 = SUCCEEDED(fr->WritePixels(H, W*4, (UINT)bgra.size(), bgra.data())) &&
                      SUCCEEDED(fr->Commit()) && SUCCEEDED(enc.Commit());
                fr->Release(); if (pr) pr->Release();
            }
        }
        if (ok2) {
            STATSTG st = {}; s2->Stat(&st, STATFLAG_NONAME);
            std::vector<uint8_t> bytes((size_t)st.cbSize.QuadPart);
            LARGE_INTEGER zero = {}; s2->Seek(zero, STREAM_SEEK_SET, nullptr);
            ULONG rd = 0; s2->Read(bytes.data(), (ULONG)bytes.size(), &rd);
            StarMetadataBlobs blobs;
            ok2 = StarExtractMetadata(bytes.data(), bytes.size(), blobs) &&
                  blobs.tags.count("Make") && blobs.tags["Make"] == "StarCam" && !blobs.xmp.empty();
            printf("  metadata %s make=%s xmp=%zu exif=%zu\n", fmt,
                   blobs.tags.count("Make") ? blobs.tags["Make"].c_str() : "-",
                   blobs.xmp.size(), blobs.exif.size());
        }
        s2->Release();
        char name[64]; snprintf(name, sizeof(name), "wic-metadata-%s-roundtrip", fmt);
        Report(name, ok2);
        ok = ok && ok2;
    }
    return ok;
}

static bool TiffMultipageTest() {
    const UINT W = 16, H = 12;
    IStream* stream = SHCreateMemStream(nullptr, 0);
    bool ok = false;
    {
        CStarWicEncoder enc; GUID c = GUID_NULL; StarWicContainerFormatForName("tiff", &c);
        enc.Initialize(stream, WICBitmapEncoderNoCache); enc.SetContainerFormat(c);
        for (int i = 0; i < 3; i++) {
            IWICBitmapFrameEncode* fr = nullptr; IPropertyBag2* pr = nullptr;
            if (FAILED(enc.CreateNewFrame(&fr, &pr)) || !fr) break;
            fr->Initialize(pr); fr->SetSize(W, H);
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA; fr->SetPixelFormat(&pf);
            std::vector<uint8_t> bgra(W*H*4, (uint8_t)(60 + i * 60));
            for (size_t j = 3; j < bgra.size(); j += 4) bgra[j] = 255;
            fr->WritePixels(H, W*4, (UINT)bgra.size(), bgra.data());
            fr->Commit(); fr->Release(); if (pr) pr->Release();
        }
        ok = SUCCEEDED(enc.Commit());
    }
    if (ok) {
        LARGE_INTEGER zero = {}; stream->Seek(zero, STREAM_SEEK_SET, nullptr);
        CStarWicDecoder dec; UINT count = 0;
        ok = SUCCEEDED(dec.Initialize(stream, WICDecodeMetadataCacheOnDemand)) &&
             SUCCEEDED(dec.GetFrameCount(&count)) && count == 3;
        printf("  tiff multipage frames=%u\n", count);
    }
    stream->Release();
    Report("wic-tiff-multipage-encode", ok);
    return ok;
}

static bool JxlAnimationTest() {
    if (!StarWicEncoderFormatAvailableByName("jxl")) {
        Report("wic-jxl-animation-roundtrip", false, true);
        return true;
    }
    // Large enough that the jpegxl_anim demuxer can probe it (tiny
    // animations fall back to direct codec decode without delays).
    const UINT W = 256, H = 192;
    const int delays[3] = {200, 500, 1000};
    const uint8_t base[3][3] = {{200, 30, 30}, {30, 200, 30}, {30, 30, 200}};
    IStream* stream = SHCreateMemStream(nullptr, 0);
    bool ok = false;
    {
        CStarWicEncoder enc; GUID c = GUID_NULL;
        StarWicContainerFormatForName("jxl", &c);
        ok = SUCCEEDED(enc.Initialize(stream, WICBitmapEncoderNoCache)) &&
             SUCCEEDED(enc.SetContainerFormat(c));
        for (int i = 0; ok && i < 3; i++) {
            IWICBitmapFrameEncode* fr = nullptr; IPropertyBag2* pr = nullptr;
            ok = SUCCEEDED(enc.CreateNewFrame(&fr, &pr)) && fr && pr;
            if (!ok) break;
            auto setProp = [&](const wchar_t* name, VARIANT& v) {
                PROPBAG2 bag = {};
                bag.dwType = PROPBAG2_TYPE_DATA;
                bag.vt = v.vt;
                bag.pstrName = const_cast<LPOLESTR>(name);
                pr->Write(1, &bag, &v);
            };
            VARIANT v; VariantInit(&v);
            v.vt = VT_I4; v.lVal = delays[i]; setProp(L"FrameDelay", v);
            v.vt = VT_BOOL; v.boolVal = VARIANT_TRUE; setProp(L"Lossless", v);
            if (i == 0) { v.vt = VT_I4; v.lVal = 3; setProp(L"LoopCount", v); }
            fr->Initialize(pr); fr->SetSize(W, H);
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            fr->SetPixelFormat(&pf);
            std::vector<uint8_t> bgra(W * H * 4);
            uint32_t lcg = 0x1234567u + (uint32_t)i * 0x9E3779B9u;
            for (UINT y = 0; y < H; y++) for (UINT x = 0; x < W; x++) {
                uint8_t* p = &bgra[(y * W + x) * 4];
                lcg = lcg * 1664525u + 1013904223u;
                int noise = (int)((lcg >> 24) & 0x3F) - 32;
                auto clamp = [](int v) {
                    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
                };
                p[0] = clamp(base[i][2] / 2 + (int)x / 4 + noise); // B
                p[1] = clamp(base[i][1] / 2 + (int)y / 4 + noise); // G
                p[2] = clamp(base[i][0] + noise);                  // R
                p[3] = 255;
            }
            ok = SUCCEEDED(fr->WritePixels(H, W * 4, (UINT)bgra.size(),
                                           bgra.data())) &&
                 SUCCEEDED(fr->Commit());
            fr->Release(); pr->Release();
        }
        ok = ok && SUCCEEDED(enc.Commit());
    }
    if (ok) {
        STATSTG st = {}; stream->Stat(&st, STATFLAG_NONAME);
        printf("  jxl-anim encoded=%lld\n", (long long)st.cbSize.QuadPart);
        LARGE_INTEGER zero = {}; stream->Seek(zero, STREAM_SEEK_SET, nullptr);
        CStarWicDecoder dec; UINT count = 0;
        ok = SUCCEEDED(dec.Initialize(stream, WICDecodeMetadataCacheOnDemand)) &&
             SUCCEEDED(dec.GetFrameCount(&count)) && count == 3;
        printf("  jxl-anim frames=%u\n", count);
        // FFmpeg libjxl_anim: last frame repeats the previous delay.
        const int expectDelay[3] = {200, 500, 500};
        for (int i = 0; ok && i < 3; i++) {
            IWICBitmapFrameDecode* df = nullptr;
            UINT dw = 0, dh = 0;
            ok = SUCCEEDED(dec.GetFrame(i, &df)) && df &&
                 SUCCEEDED(df->GetSize(&dw, &dh)) && dw == W && dh == H;
            if (ok) {
                std::vector<uint8_t> px(W * H * 4);
                ok = SUCCEEDED(df->CopyPixels(nullptr, W * 4,
                                              (UINT)px.size(), px.data()));
                const uint8_t* center = &px[((size_t)(H / 2) * W + W / 2) * 4];
                printf("  jxl-anim frame%d center BGRA=%d,%d,%d,%d\n", i,
                       center[0], center[1], center[2], center[3]);
                // Dominant channel must match the frame's base color
                // (BGRA order: frame0 red, frame1 green, frame2 blue).
                int dom = 2 - i;
                ok = center[dom] > center[(dom + 1) % 3] + 40 &&
                     center[dom] > center[(dom + 2) % 3] + 40;
            }
            IWICMetadataQueryReader* reader = nullptr;
            if (ok && SUCCEEDED(df->GetMetadataQueryReader(&reader)) && reader) {
                PROPVARIANT v; PropVariantInit(&v);
                bool hasDelay =
                    SUCCEEDED(reader->GetMetadataByName(L"FrameDelay", &v)) &&
                    v.vt == VT_LPWSTR && v.pwszVal &&
                    wcstol(v.pwszVal, nullptr, 10) == expectDelay[i];
                printf("  jxl-anim frame%d delay=%ls expect=%d\n", i,
                       (v.vt == VT_LPWSTR && v.pwszVal) ? v.pwszVal : L"-",
                       expectDelay[i]);
                PropVariantClear(&v);
                PropVariantInit(&v);
                bool hasLoop =
                    SUCCEEDED(reader->GetMetadataByName(L"LoopCount", &v)) &&
                    v.vt == VT_LPWSTR && v.pwszVal &&
                    wcstol(v.pwszVal, nullptr, 10) == 3;
                printf("  jxl-anim frame%d loop=%ls\n", i,
                       (v.vt == VT_LPWSTR && v.pwszVal) ? v.pwszVal : L"-");
                PropVariantClear(&v);
                ok = hasDelay && hasLoop;
                reader->Release();
            } else ok = false;
            if (df) df->Release();
        }
    }
    stream->Release();
    Report("wic-jxl-animation-roundtrip", ok);
    return ok;
}

static bool PerCodecMftTest() {
    int count = 0; const StarMftFamily* fams = StarMftFamilies(count);
    int avail = 0;
    for (int i = 0; i < count; i++) if (StarMftFamilyAvailable(fams[i])) avail++;
    printf("  per-codec families=%d available=%d\n", count, avail);
    bool ok = count >= 20 && avail >= 10;
    // Family-restricted decoder: hevc family must reject H264 input type, accept HEVC
    const StarMftFamily* hevc = StarMftFamilyByKey(L"hevc");
    if (hevc) {
        StarMftSetPendingFamily(L"hevc");
        CStarMftVideoDecoder dec;
        StarMftSetPendingFamily(nullptr);
        ComPtr<IMFMediaType> mt; MFCreateMediaType(&mt);
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        HRESULT hrH264 = dec.SetInputType(0, mt.Get(), MFT_SET_TYPE_TEST_ONLY);
        mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_HEVC);
        HRESULT hrHevc = dec.SetInputType(0, mt.Get(), MFT_SET_TYPE_TEST_ONLY);
        printf("  hevc-family h264 hr=0x%08lx hevc hr=0x%08lx\n", (unsigned long)hrH264, (unsigned long)hrHevc);
        ok = ok && FAILED(hrH264) && SUCCEEDED(hrHevc);
        // GetInputAvailableType only lists family subtypes
        IMFMediaType* at = nullptr; int listed = 0;
        for (DWORD i = 0; SUCCEEDED(dec.GetInputAvailableType(0, i, &at)) && at; i++) {
            GUID sub = GUID_NULL; at->GetGUID(MF_MT_SUBTYPE, &sub);
            if (!StarMftFamilyAcceptsSubtype(hevc, sub)) ok = false;
            listed++; at->Release(); at = nullptr;
        }
        printf("  hevc-family listed types=%d\n", listed);
        ok = ok && listed > 0;
    } else ok = false;
    Report("mft-per-codec-families", ok);
    return ok;
}

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    const char* fmts[] = { "png", "jpeg", "bmp", "gif", "tiff", "webp", "qoi", "tga", "avif", "jxl", "exr", "dpx", "heic" };
    for (const char* f : fmts) WicRoundTrip(f);
    MftVideoEncoderTest();
    MftProcessorTest();
    SvgPdfTest();
    MetadataRoundTripTest();
    TiffMultipageTest();
    JxlAnimationTest();
    PerCodecMftTest();
    { std::wstring r; bool ok = StarHardwareSelfTest(r); printf("%ls\n", r.c_str()); Report("hw-mft-async-sinks", ok); }
    { std::wstring r; bool ok = StarSvgPdf29SelfTest(r); printf("%ls\n", r.c_str()); Report("svg-pdf-font-filters", ok); }
    printf("RESULT pass=%d fail=%d skip=%d\n", g_pass, g_fail, g_skip);
    MFShutdown();
    CoUninitialize();
    return g_fail;
}
