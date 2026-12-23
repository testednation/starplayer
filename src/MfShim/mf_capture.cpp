// StarPlayer app-local MF shim -- capture devices. See mf_capture.h.
// Linked into mf.dll only. No mfuuid/uuid import lib: DirectShow and
// WASAPI GUIDs are defined here by value.
#include "mf_capture.h"

#include <algorithm>
#include <cstring>
#include <thread>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

#ifndef AUDCLNT_STREAMFLAGS_LOOPBACK
#define AUDCLNT_STREAMFLAGS_LOOPBACK 0x00020000
#endif

namespace shim {

// DirectShow ICreateDevEnum, implemented by the OS (quartz.dll), not by
// this TU. It must have external linkage: inside the anonymous namespace
// below, GCC assumes all derivations are visible here and, the method
// being pure in the only visible type, -O2/-O3 devirtualization replaces
// CreateClassEnumerator() with a direct __cxa_pure_virtual call (weak
// undefined, i.e. a jump to address 0) -- the same root cause as the
// -O3 session-test crash in shim_test.cpp. Keep it in shim::, outside
// the anonymous namespace, so the ordinary vtable call is emitted.
struct ICreateDevEnumShim : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateClassEnumerator(
        REFCLSID clsidDeviceClass, IEnumMoniker** ppEnumMoniker,
        DWORD dwFlags) = 0;
};

namespace {

// DirectShow device enumeration GUIDs (strmif.h values).
const CLSID kClsidSystemDeviceEnum =
    {0x62be5d10, 0x60eb, 0x11d0, {0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86}};
const IID kIidCreateDevEnum =
    {0x29840822, 0x5b84, 0x11d0, {0xbd, 0x3e, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86}};
const CLSID kClsidVideoInputDeviceCategory =
    {0x860bb310, 0x5d01, 0x11d0, {0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86}};
const IID kIidPropertyBag =
    {0x55272a00, 0x42cb, 0x11ce, {0x81, 0x35, 0x00, 0xaa, 0x00, 0x4b, 0xb8, 0x51}};
// WASAPI GUIDs (mmdeviceapi.h / audioclient.h values).
const CLSID kClsidMmDeviceEnumerator =
    {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
const IID kIidMmDeviceEnumerator =
    {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
const IID kIidAudioClient =
    {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
// PKEY_Device_FriendlyName (functiondiscoverykeys_devpkey.h value).
const PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
const IID kIidAudioCaptureClient =
    {0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}};

struct DeviceInfo {
    bool video = true;
    bool screen = false;
    bool loopback = false;
    std::wstring friendlyName;
    std::wstring symbolicLink; // camera DevicePath / screen / loopback marker
    std::wstring endpointId;   // WASAPI endpoint id (audio)
};

std::vector<DeviceInfo> EnumerateCameras() {
    std::vector<DeviceInfo> devices;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ICreateDevEnumShim* devEnum = nullptr;
    HRESULT hr = CoCreateInstance(kClsidSystemDeviceEnum, nullptr, CLSCTX_ALL,
                                  kIidCreateDevEnum, (void**)&devEnum);
    if (FAILED(hr) || !devEnum) return devices;
    IEnumMoniker* enumMoniker = nullptr;
    hr = devEnum->CreateClassEnumerator(kClsidVideoInputDeviceCategory,
                                        &enumMoniker, 0);
    devEnum->Release();
    if (FAILED(hr) || !enumMoniker) return devices; // S_FALSE = no devices
    IMoniker* moniker = nullptr;
    while (enumMoniker->Next(1, &moniker, nullptr) == S_OK && moniker) {
        IPropertyBag* bag = nullptr;
        if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, kIidPropertyBag,
                                             (void**)&bag)) && bag) {
            DeviceInfo info;
            info.video = true;
            VARIANT var;
            VariantInit(&var);
            if (SUCCEEDED(bag->Read(L"FriendlyName", &var, nullptr)) &&
                var.vt == VT_BSTR && var.bstrVal)
                info.friendlyName = var.bstrVal;
            VariantClear(&var);
            VariantInit(&var);
            if (SUCCEEDED(bag->Read(L"DevicePath", &var, nullptr)) &&
                var.vt == VT_BSTR && var.bstrVal)
                info.symbolicLink = var.bstrVal;
            VariantClear(&var);
            if (!info.friendlyName.empty()) devices.push_back(info);
            bag->Release();
        }
        moniker->Release();
        moniker = nullptr;
    }
    enumMoniker->Release();
    return devices;
}

std::vector<DeviceInfo> EnumerateAudioEndpoints(EDataFlow flow, bool loopback) {
    std::vector<DeviceInfo> devices;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(kClsidMmDeviceEnumerator, nullptr, CLSCTX_ALL,
                                  kIidMmDeviceEnumerator, (void**)&enumerator);
    if (FAILED(hr) || !enumerator) return devices;
    IMMDeviceCollection* collection = nullptr;
    hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection);
    enumerator->Release();
    if (FAILED(hr) || !collection) return devices;
    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; i++) {
        IMMDevice* device = nullptr;
        if (FAILED(collection->Item(i, &device)) || !device) continue;
        DeviceInfo info;
        info.video = false;
        info.loopback = loopback;
        LPWSTR id = nullptr;
        if (SUCCEEDED(device->GetId(&id)) && id) {
            info.endpointId = id;
            CoTaskMemFree(id);
        }
        IPropertyStore* store = nullptr;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && store) {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            if (SUCCEEDED(store->GetValue(kPkeyDeviceFriendlyName, &pv)) &&
                pv.vt == VT_LPWSTR && pv.pwszVal)
                info.friendlyName = pv.pwszVal;
            PropVariantClear(&pv);
            store->Release();
        }
        if (info.friendlyName.empty()) info.friendlyName = L"Audio device";
        if (loopback) {
            info.friendlyName += L" (loopback)";
            info.symbolicLink = L"starplayer-loopback:" + info.endpointId;
        } else {
            info.symbolicLink = info.endpointId;
        }
        devices.push_back(info);
        device->Release();
    }
    collection->Release();
    return devices;
}

std::vector<DeviceInfo> EnumerateAllDevices() {
    std::vector<DeviceInfo> devices = EnumerateCameras();
    DeviceInfo screen;
    screen.video = true;
    screen.screen = true;
    screen.friendlyName = L"StarPlayer Screen Capture";
    screen.symbolicLink = L"starplayer-screen:";
    devices.push_back(screen);
    auto capture = EnumerateAudioEndpoints(eCapture, false);
    devices.insert(devices.end(), capture.begin(), capture.end());
    auto loopback = EnumerateAudioEndpoints(eRender, true);
    devices.insert(devices.end(), loopback.begin(), loopback.end());
    return devices;
}

// ============================================================================
// Capture media source
// ============================================================================
class CCaptureSource;
class CCaptureStream : public IMFMediaStream, public RefCounted {
    friend class CCaptureSource;
    CCaptureSource* m_source; // weak; source owns the stream
    ComPtr<CEventQueue> m_queue;
    ComPtr<IMFStreamDescriptor> m_descriptor;
    std::mutex m_lock;
    std::deque<ComPtr<IUnknown>> m_tokens;
    std::deque<ComPtr<IMFSample>> m_samples;
    bool m_eos = false;
    void DeliverLocked() {
        while (!m_tokens.empty() && !m_samples.empty()) {
            ComPtr<IUnknown> token = m_tokens.front(); m_tokens.pop_front();
            ComPtr<IMFSample> sample = m_samples.front(); m_samples.pop_front();
            if (token) sample->SetUnknown(MFSampleExtension_Token, token.Get());
            PROPVARIANT pv; PropVariantInit(&pv);
            pv.vt = VT_UNKNOWN; pv.punkVal = sample.Get();
            m_queue->QueueEventParams(MEMediaSample, GUID_NULL, S_OK, &pv);
        }
        if (m_eos && !m_tokens.empty()) {
            m_tokens.clear();
            m_queue->QueueEventParams(MEEndOfStream, GUID_NULL, S_OK, nullptr);
        }
    }
public:
    CCaptureStream(CCaptureSource* source, IMFStreamDescriptor* descriptor)
        : m_source(source), m_queue(new CEventQueue()),
          m_descriptor(descriptor) {
        if (m_descriptor) m_descriptor->AddRef();
    }
    void DetachSource() { m_source = nullptr; }
    void PushSample(IMFSample* sample) {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_samples.size() > 30) m_samples.pop_front(); // drop oldest live frame
        ComPtr<IMFSample> held(sample); held->AddRef();
        m_samples.push_back(held);
        DeliverLocked();
    }
    void SignalEos() {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_eos = true;
        DeliverLocked();
    }
    void Reset() {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_tokens.clear();
        m_samples.clear();
        m_eos = false;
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
    HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource** ppSource) override;
    HRESULT STDMETHODCALLTYPE GetStreamDescriptor(IMFStreamDescriptor** ppDescriptor) override {
        if (!ppDescriptor) return E_POINTER;
        *ppDescriptor = m_descriptor.Get();
        if (*ppDescriptor) (*ppDescriptor)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RequestSample(IUnknown* token) override {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (token) {
            ComPtr<IUnknown> held(token); held->AddRef();
            m_tokens.push_back(held);
        } else {
            m_tokens.push_back(ComPtr<IUnknown>());
        }
        DeliverLocked();
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CCaptureStream::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
        IsEqualGUID(riid, IID_IMFMediaStream)) {
        *ppv = static_cast<IMFMediaStream*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CCaptureStream::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CCaptureStream::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}

class CCaptureSource : public IMFMediaSource, public RefCounted {
    DeviceInfo m_device;
    ComPtr<CEventQueue> m_queue;
    ComPtr<CCaptureStream> m_stream;
    ComPtr<CPresentationDescriptor> m_presentation;
    int m_width = 0, m_height = 0, m_fps = 30;
    int m_rate = 48000, m_channels = 2;
    enum class State { Stopped, Started, Paused, Shutdown } m_state = State::Stopped;
    std::thread m_thread;
    std::atomic<bool> m_stopThread{false};
    MFTIME m_startSystemTime = 0;
    SwsContext* m_sws = nullptr;

    HRESULT MakeVideoSample(const BYTE* bgra, int width, int height, int stride,
                            LONGLONG time, IMFSample** ppSample) {
        ComPtr<IMFSample> sample;
        HRESULT hr = CreateSample(sample.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        DWORD size = (DWORD)width * height * 3 / 2;
        ComPtr<IMFMediaBuffer> buffer;
        hr = CreateMemoryBuffer(size, 0, buffer.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
        buffer->Lock(&dest, &maxLen, &curLen);
        uint8_t* planes[4] = {dest, dest + (size_t)width * height, nullptr, nullptr};
        int strides[4] = {width, width, 0, 0};
        const uint8_t* srcPlanes[4] = {bgra, nullptr, nullptr, nullptr};
        int srcStrides[4] = {stride, 0, 0, 0};
        m_sws = sws_getCachedContext(m_sws, width, height, AV_PIX_FMT_BGRA,
                                     m_width, m_height, AV_PIX_FMT_NV12,
                                     SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_sws) { buffer->Unlock(); return E_OUTOFMEMORY; }
        sws_scale(m_sws, srcPlanes, srcStrides, 0, height, planes, strides);
        buffer->Unlock();
        buffer->SetCurrentLength(size);
        sample->AddBuffer(buffer.Get());
        sample->SetSampleTime(time);
        sample->SetSampleDuration(10000000 / (m_fps ? m_fps : 30));
        sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
        *ppSample = sample.Detach();
        return S_OK;
    }
    LONGLONG NowRelative() {
        return (LONGLONG)(SystemTime100ns() - m_startSystemTime);
    }
    void CaptureScreenLoop() {
        // DXGI desktop duplication first, GDI BitBlt fallback.
        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* context = nullptr;
        IDXGIOutputDuplication* duplication = nullptr;
        ID3D11Texture2D* staging = nullptr;
        D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0,
                                      D3D_FEATURE_LEVEL_10_0};
        if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE,
                                        nullptr, 0, levels, 2,
                                        D3D11_SDK_VERSION, &device, nullptr,
                                        &context)) && device) {
            IDXGIDevice* dxgiDevice = nullptr;
            IDXGIAdapter* adapter = nullptr;
            IDXGIOutput* output = nullptr;
            IDXGIOutput1* output1 = nullptr;
            if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) &&
                SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) &&
                SUCCEEDED(adapter->EnumOutputs(0, &output)) &&
                SUCCEEDED(output->QueryInterface(IID_PPV_ARGS(&output1))))
                output1->DuplicateOutput(device, &duplication);
            if (output1) output1->Release();
            if (output) output->Release();
            if (adapter) adapter->Release();
            if (dxgiDevice) dxgiDevice->Release();
        }
        std::vector<BYTE> bgra;
        while (!m_stopThread) {
            LONGLONG time = NowRelative();
            bool captured = false;
            if (duplication) {
                IDXGIResource* resource = nullptr;
                DXGI_OUTDUPL_FRAME_INFO info{};
                HRESULT hr = duplication->AcquireNextFrame(100, &info, &resource);
                if (SUCCEEDED(hr) && resource) {
                    ID3D11Texture2D* texture = nullptr;
                    if (SUCCEEDED(resource->QueryInterface(
                            IID_PPV_ARGS(&texture))) && texture) {
                        D3D11_TEXTURE2D_DESC desc{};
                        texture->GetDesc(&desc);
                        if (!staging) {
                            desc.Usage = D3D11_USAGE_STAGING;
                            desc.BindFlags = 0;
                            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                            desc.MiscFlags = 0;
                            device->CreateTexture2D(&desc, nullptr, &staging);
                        }
                        if (staging) {
                            context->CopyResource(staging, texture);
                            D3D11_MAPPED_SUBRESOURCE mapped{};
                            if (SUCCEEDED(context->Map(staging, 0,
                                                       D3D11_MAP_READ, 0,
                                                       &mapped))) {
                                ComPtr<IMFSample> sample;
                                if (SUCCEEDED(MakeVideoSample(
                                        (const BYTE*)mapped.pData,
                                        (int)desc.Width, (int)desc.Height,
                                        (int)mapped.RowPitch, time,
                                        sample.ReleaseAndGetAddressOf())))
                                    m_stream->PushSample(sample.Get());
                                context->Unmap(staging, 0);
                                captured = true;
                            }
                        }
                        texture->Release();
                    }
                    resource->Release();
                    duplication->ReleaseFrame();
                } else if (hr == DXGI_ERROR_ACCESS_LOST) {
                    duplication->Release();
                    duplication = nullptr; // fall through to GDI
                }
            }
            if (!captured && !duplication) {
                // GDI fallback.
                HDC screenDc = GetDC(nullptr);
                HDC memDc = CreateCompatibleDC(screenDc);
                HBITMAP bitmap = CreateCompatibleBitmap(screenDc, m_width,
                                                        m_height);
                HGDIOBJ old = SelectObject(memDc, bitmap);
                BitBlt(memDc, 0, 0, m_width, m_height, screenDc, 0, 0,
                       SRCCOPY | CAPTUREBLT);
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = m_width;
                info.bmiHeader.biHeight = -m_height;
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                info.bmiHeader.biCompression = BI_RGB;
                bgra.assign((size_t)m_width * m_height * 4, 0);
                if (GetDIBits(memDc, bitmap, 0, m_height, bgra.data(), &info,
                              DIB_RGB_COLORS)) {
                    ComPtr<IMFSample> sample;
                    if (SUCCEEDED(MakeVideoSample(
                            bgra.data(), m_width, m_height, m_width * 4, time,
                            sample.ReleaseAndGetAddressOf())))
                        m_stream->PushSample(sample.Get());
                }
                SelectObject(memDc, old);
                DeleteObject(bitmap);
                DeleteDC(memDc);
                ReleaseDC(nullptr, screenDc);
            }
            Sleep(1000 / (m_fps ? m_fps : 30));
        }
        if (staging) staging->Release();
        if (duplication) duplication->Release();
        if (context) context->Release();
        if (device) device->Release();
    }
    void CaptureCameraLoop() {
        // FFmpeg dshow input; libavdevice is loaded dynamically so the shim
        // has no hard dependency on it.
        typedef void (*AvdeviceRegisterAllFn)();
        HMODULE avdevice = LoadLibraryW(L"avdevice-63.dll");
        if (!avdevice) avdevice = LoadLibraryW(L"avdevice.dll");
        if (avdevice) {
            auto registerAll = (AvdeviceRegisterAllFn)GetProcAddress(
                avdevice, "avdevice_register_all");
            if (registerAll) registerAll();
        }
        const AVInputFormat* format = av_find_input_format("dshow");
        if (!format) {
            m_stream->SignalEos();
            return;
        }
        std::string url = "video=" + WideToUtf8(m_device.friendlyName.c_str());
        AVFormatContext* fmt = nullptr;
        if (avformat_open_input(&fmt, url.c_str(), format, nullptr) < 0) {
            m_stream->SignalEos();
            return;
        }
        avformat_find_stream_info(fmt, nullptr);
        int streamIndex = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1,
                                              nullptr, 0);
        if (streamIndex < 0) {
            avformat_close_input(&fmt);
            m_stream->SignalEos();
            return;
        }
        AVStream* stream = fmt->streams[streamIndex];
        const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
        AVCodecContext* dec = codec ? avcodec_alloc_context3(codec) : nullptr;
        if (!dec || avcodec_parameters_to_context(dec, stream->codecpar) < 0 ||
            avcodec_open2(dec, codec, nullptr) < 0) {
            if (dec) avcodec_free_context(&dec);
            avformat_close_input(&fmt);
            m_stream->SignalEos();
            return;
        }
        AVPacket* pkt = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        std::vector<BYTE> bgra;
        while (!m_stopThread && av_read_frame(fmt, pkt) >= 0) {
            if (pkt->stream_index == streamIndex &&
                avcodec_send_packet(dec, pkt) >= 0) {
                while (avcodec_receive_frame(dec, frame) >= 0) {
                    // Convert decoded frame to BGRA then reuse the NV12 path.
                    bgra.assign((size_t)frame->width * frame->height * 4, 0);
                    uint8_t* planes[4] = {bgra.data(), nullptr, nullptr, nullptr};
                    int strides[4] = {frame->width * 4, 0, 0, 0};
                    SwsContext* sws = sws_getCachedContext(
                        nullptr, frame->width, frame->height,
                        (AVPixelFormat)frame->format, frame->width,
                        frame->height, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr,
                        nullptr, nullptr);
                    if (sws) {
                        sws_scale(sws, frame->data, frame->linesize, 0,
                                  frame->height, planes, strides);
                        sws_freeContext(sws);
                        ComPtr<IMFSample> sample;
                        if (SUCCEEDED(MakeVideoSample(
                                bgra.data(), frame->width, frame->height,
                                frame->width * 4, NowRelative(),
                                sample.ReleaseAndGetAddressOf())))
                            m_stream->PushSample(sample.Get());
                    }
                }
            }
            av_packet_unref(pkt);
        }
        av_frame_free(&frame);
        av_packet_free(&pkt);
        avcodec_free_context(&dec);
        avformat_close_input(&fmt);
        m_stream->SignalEos();
    }
    void CaptureAudioLoop() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* client = nullptr;
        IAudioCaptureClient* capture = nullptr;
        WAVEFORMATEX* mixFormat = nullptr;
        HRESULT hr = CoCreateInstance(kClsidMmDeviceEnumerator, nullptr,
                                      CLSCTX_ALL, kIidMmDeviceEnumerator,
                                      (void**)&enumerator);
        if (SUCCEEDED(hr) && enumerator) {
            if (!m_device.endpointId.empty())
                hr = enumerator->GetDevice(m_device.endpointId.c_str(), &device);
            if (FAILED(hr) || !device)
                hr = enumerator->GetDefaultAudioEndpoint(
                    m_device.loopback ? eRender : eCapture, eConsole, &device);
            enumerator->Release();
        }
        if (FAILED(hr) || !device ||
            FAILED(device->Activate(kIidAudioClient, CLSCTX_ALL, nullptr,
                                    (void**)&client)) || !client ||
            FAILED(client->GetMixFormat(&mixFormat)) || !mixFormat) {
            if (device) device->Release();
            m_stream->SignalEos();
            return;
        }
        m_rate = mixFormat->nSamplesPerSec;
        m_channels = mixFormat->nChannels;
        bool floatFormat = mixFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                           (mixFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                            mixFormat->cbSize >= 22 &&
                            ((WAVEFORMATEXTENSIBLE*)mixFormat)->SubFormat.Data1 == 3);
        DWORD flags = m_device.loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 10000000, 0,
                                mixFormat, nullptr);
        if (SUCCEEDED(hr))
            hr = client->GetService(kIidAudioCaptureClient, (void**)&capture);
        if (SUCCEEDED(hr)) hr = client->Start();
        if (FAILED(hr) || !capture) {
            if (capture) capture->Release();
            client->Release();
            device->Release();
            CoTaskMemFree(mixFormat);
            m_stream->SignalEos();
            return;
        }
        int bits = mixFormat->wBitsPerSample;
        while (!m_stopThread) {
            UINT32 packetFrames = 0;
            if (FAILED(capture->GetNextPacketSize(&packetFrames)) ||
                packetFrames == 0) {
                Sleep(5);
                continue;
            }
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD bufferFlags = 0;
            if (FAILED(capture->GetBuffer(&data, &frames, &bufferFlags,
                                          nullptr, nullptr)))
                break;
            // Convert to interleaved PCM16.
            std::vector<BYTE> pcm((size_t)frames * m_channels * 2, 0);
            if (!(bufferFlags & AUDCLNT_BUFFERFLAGS_SILENT) && data) {
                for (UINT32 f = 0; f < frames; f++) {
                    for (int c = 0; c < m_channels; c++) {
                        float value = 0;
                        const BYTE* p = data + ((size_t)f * m_channels + c) *
                                                   (bits / 8);
                        if (floatFormat) memcpy(&value, p, 4);
                        else if (bits == 16) {
                            int16_t v; memcpy(&v, p, 2); value = v / 32768.0f;
                        } else if (bits == 32) {
                            int32_t v; memcpy(&v, p, 4);
                            value = v / 2147483648.0f;
                        }
                        int16_t out = (int16_t)std::max(
                            -32768.0f, std::min(32767.0f, value * 32767.0f));
                        memcpy(pcm.data() + ((size_t)f * m_channels + c) * 2,
                               &out, 2);
                    }
                }
            }
            capture->ReleaseBuffer(frames);
            ComPtr<IMFSample> sample;
            if (SUCCEEDED(CreateSample(sample.ReleaseAndGetAddressOf()))) {
                ComPtr<IMFMediaBuffer> buffer;
                if (SUCCEEDED(CreateMemoryBuffer(
                        (DWORD)pcm.size(), 0, buffer.ReleaseAndGetAddressOf()))) {
                    BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
                    buffer->Lock(&dest, &maxLen, &curLen);
                    memcpy(dest, pcm.data(), pcm.size());
                    buffer->Unlock();
                    buffer->SetCurrentLength((DWORD)pcm.size());
                    sample->AddBuffer(buffer.Get());
                    sample->SetSampleTime(NowRelative());
                    sample->SetSampleDuration(
                        m_rate ? (LONGLONG)frames * 10000000 / m_rate : 0);
                    m_stream->PushSample(sample.Get());
                }
            }
        }
        client->Stop();
        capture->Release();
        client->Release();
        device->Release();
        CoTaskMemFree(mixFormat);
    }
    void StopThread() {
        m_stopThread = true;
        if (m_thread.joinable()) m_thread.join();
        m_stopThread = false;
    }
public:
    explicit CCaptureSource(DeviceInfo device)
        : m_device(std::move(device)), m_queue(new CEventQueue()) {}
    ~CCaptureSource() {
        StopThread();
        if (m_sws) sws_freeContext(m_sws);
        if (m_stream) m_stream->DetachSource();
    }
    HRESULT Init() {
        ComPtr<IMFMediaType> type;
        HRESULT hr = CreateMediaType(type.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        if (m_device.video) {
            if (m_device.screen) {
                m_width = GetSystemMetrics(SM_CXSCREEN);
                m_height = GetSystemMetrics(SM_CYSCREEN);
                if (m_width <= 0) m_width = 1280;
                if (m_height <= 0) m_height = 720;
                // NV12 needs even dimensions.
                m_width &= ~1;
                m_height &= ~1;
            } else {
                m_width = 640;
                m_height = 480;
            }
            type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
            type->SetUINT64(MF_MT_FRAME_SIZE,
                            ((UINT64)(UINT32)m_width << 32) | (UINT32)m_height);
            type->SetUINT64(MF_MT_FRAME_RATE, ((UINT64)30 << 32) | 1);
            type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            type->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)m_width);
        } else {
            type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)m_rate);
            type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)m_channels);
            type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,
                            (UINT32)m_channels * 2);
            type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                            (UINT32)m_rate * (UINT32)m_channels * 2);
        }
        type->SetUINT32(MF_MT_COMPRESSED, 0);
        std::vector<ComPtr<IMFMediaType>> types;
        types.push_back(type);
        ComPtr<CStreamDescriptor> descriptor(
            new CStreamDescriptor(0, std::move(types)));
        descriptor->SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
                              m_device.friendlyName.c_str());
        m_stream = ComPtr<CCaptureStream>(
            new CCaptureStream(this, descriptor.Get()));
        std::vector<ComPtr<IMFStreamDescriptor>> descriptors;
        ComPtr<IMFStreamDescriptor> descriptorIface(descriptor.Get());
        descriptorIface->AddRef();
        descriptors.push_back(descriptorIface);
        m_presentation = ComPtr<CPresentationDescriptor>(
            new CPresentationDescriptor(descriptors, std::vector<bool>{true}));
        return S_OK;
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
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* characteristics) override {
        if (!characteristics) return E_POINTER;
        *characteristics = MFMEDIASOURCE_IS_LIVE | MFMEDIASOURCE_CAN_PAUSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(
        IMFPresentationDescriptor** ppDescriptor) override {
        if (!ppDescriptor) return E_POINTER;
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        return m_presentation->Clone(ppDescriptor);
    }
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor* pd,
                                    const GUID* timeFormat,
                                    const PROPVARIANT* startPosition) override {
        if (!pd) return E_POINTER;
        if (timeFormat && !IsEqualGUID(*timeFormat, GUID_NULL))
            return MF_E_UNSUPPORTED_TIME_FORMAT;
        (void)startPosition; // live source: always "now"
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        bool firstStart = m_state == State::Stopped;
        if (firstStart) {
            m_stream->Reset();
            m_startSystemTime = SystemTime100ns();
            m_stopThread = false;
            if (m_device.screen)
                m_thread = std::thread([this] { CaptureScreenLoop(); });
            else if (m_device.video)
                m_thread = std::thread([this] { CaptureCameraLoop(); });
            else
                m_thread = std::thread([this] { CaptureAudioLoop(); });
        }
        m_state = State::Started;
        {
            PROPVARIANT pv; PropVariantInit(&pv);
            pv.vt = VT_UNKNOWN; pv.punkVal = m_stream.Get();
            m_queue->QueueEventParams(firstStart ? MENewStream : MEUpdatedStream,
                                      GUID_NULL, S_OK, &pv);
        }
        PROPVARIANT pv; PropVariantInit(&pv);
        pv.vt = VT_I8; pv.hVal.QuadPart = 0;
        m_queue->QueueEventParams(MESourceStarted, GUID_NULL, S_OK, &pv);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        StopThread();
        m_state = State::Stopped;
        m_queue->QueueEventParams(MESourceStopped, GUID_NULL, S_OK, nullptr);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        if (m_state != State::Started) return MF_E_INVALID_STATE_TRANSITION;
        m_state = State::Paused; // capture thread keeps running; samples drop
        m_queue->QueueEventParams(MESourcePaused, GUID_NULL, S_OK, nullptr);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
        StopThread();
        m_state = State::Shutdown;
        m_queue->Shutdown();
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CCaptureSource::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
        IsEqualGUID(riid, IID_IMFMediaSource)) {
        *ppv = static_cast<IMFMediaSource*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CCaptureSource::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CCaptureSource::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
HRESULT STDMETHODCALLTYPE CCaptureStream::GetMediaSource(IMFMediaSource** ppSource) {
    if (!ppSource) return E_POINTER;
    if (!m_source) return MF_E_SHUTDOWN;
    *ppSource = static_cast<IMFMediaSource*>(m_source);
    (*ppSource)->AddRef();
    return S_OK;
}

class CDeviceActivate : public IMFActivate, public RefCounted {
    AttrStore m_attrs;
    DeviceInfo m_device;
    ComPtr<IUnknown> m_object;
public:
    explicit CDeviceActivate(DeviceInfo device) : m_device(std::move(device)) {
        m_attrs.SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
                          m_device.friendlyName.c_str());
        m_attrs.SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                        m_device.video
                            ? MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID
                            : MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID);
        m_attrs.SetGUID(MF_DEVSOURCE_ATTRIBUTE_MEDIA_TYPE,
                        m_device.video ? MFMediaType_Video : MFMediaType_Audio);
        if (m_device.video) {
            m_attrs.SetString(
                MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                m_device.symbolicLink.c_str());
        } else {
            m_attrs.SetString(
                MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_SYMBOLIC_LINK,
                m_device.symbolicLink.c_str());
            if (!m_device.endpointId.empty())
                m_attrs.SetString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_ENDPOINT_ID,
                    m_device.endpointId.c_str());
        }
    }
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    HRESULT STDMETHODCALLTYPE ActivateObject(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (!m_object) {
            ComPtr<CCaptureSource> source(new CCaptureSource(m_device));
            HRESULT hr = source->Init();
            if (FAILED(hr)) return hr;
            m_object = ComPtr<IUnknown>(
                static_cast<IMFMediaSource*>(source.Get()));
            m_object->AddRef();
        }
        return m_object->QueryInterface(riid, ppv);
    }
    HRESULT STDMETHODCALLTYPE ShutdownObject() override {
        if (m_object) {
            ComPtr<IMFMediaSource> source;
            if (SUCCEEDED(m_object->QueryInterface(
                    IID_IMFMediaSource, (void**)source.ReleaseAndGetAddressOf())))
                source->Shutdown();
            m_object.Reset();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DetachObject() override {
        m_object.Reset();
        return S_OK;
    }
};
HRESULT STDMETHODCALLTYPE CDeviceActivate::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFActivate)) {
        *ppv = static_cast<IMFActivate*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CDeviceActivate::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CDeviceActivate::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CDeviceActivate)

bool GetAttrString(IMFAttributes* attributes, REFGUID key, std::wstring& out) {
    if (!attributes) return false;
    LPWSTR value = nullptr;
    UINT32 length = 0;
    if (FAILED(attributes->GetAllocatedString(key, &value, &length)) || !value)
        return false;
    out = value;
    CoTaskMemFree(value);
    return true;
}

} // namespace

HRESULT EnumDeviceSources(IMFAttributes* attributes,
                          IMFActivate*** pppSourceActivate,
                          UINT32* pcSourceActivate) {
    if (!pppSourceActivate || !pcSourceActivate) return E_POINTER;
    *pppSourceActivate = nullptr;
    *pcSourceActivate = 0;
    bool wantVideo = true, wantAudio = true;
    GUID sourceType = GUID_NULL;
    if (attributes &&
        SUCCEEDED(attributes->GetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                      &sourceType))) {
        if (IsEqualGUID(sourceType,
                        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) {
            wantAudio = false;
        } else if (IsEqualGUID(
                       sourceType,
                       MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID)) {
            wantVideo = false;
        }
    }
    std::vector<DeviceInfo> devices;
    for (auto& device : EnumerateAllDevices()) {
        if (device.video && !wantVideo) continue;
        if (!device.video && !wantAudio) continue;
        devices.push_back(device);
    }
    if (devices.empty()) return S_OK; // honestly empty (e.g. Wine, no devices)
    IMFActivate** array = (IMFActivate**)CoTaskMemAlloc(
        sizeof(IMFActivate*) * devices.size());
    if (!array) return E_OUTOFMEMORY;
    for (size_t i = 0; i < devices.size(); i++)
        array[i] = new CDeviceActivate(devices[i]);
    *pppSourceActivate = array;
    *pcSourceActivate = (UINT32)devices.size();
    return S_OK;
}

HRESULT CreateDeviceSource(IMFAttributes* attributes, IMFMediaSource** ppSource) {
    if (!attributes || !ppSource) return E_POINTER;
    *ppSource = nullptr;
    DeviceInfo device;
    GUID sourceType = GUID_NULL;
    bool hasType = SUCCEEDED(attributes->GetGUID(
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &sourceType));
    device.video = !hasType ||
                   IsEqualGUID(sourceType,
                               MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    GetAttrString(attributes, MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
                  device.friendlyName);
    std::wstring link;
    if (GetAttrString(
            attributes,
            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, link) ||
        GetAttrString(
            attributes,
            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_SYMBOLIC_LINK, link))
        device.symbolicLink = link;
    GetAttrString(attributes,
                  MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_ENDPOINT_ID,
                  device.endpointId);
    if (device.symbolicLink.rfind(L"starplayer-screen:", 0) == 0) {
        device.video = true;
        device.screen = true;
        if (device.friendlyName.empty())
            device.friendlyName = L"StarPlayer Screen Capture";
    } else if (device.symbolicLink.rfind(L"starplayer-loopback:", 0) == 0) {
        device.video = false;
        device.loopback = true;
        if (device.endpointId.empty())
            device.endpointId =
                device.symbolicLink.substr(wcslen(L"starplayer-loopback:"));
    } else if (!device.video && device.endpointId.empty() &&
               !device.symbolicLink.empty()) {
        device.endpointId = device.symbolicLink;
    }
    // Resolve a friendly-name-only request against enumeration.
    if (device.friendlyName.empty() && device.symbolicLink.empty() &&
        device.endpointId.empty()) {
        for (auto& candidate : EnumerateAllDevices()) {
            if (candidate.video == device.video) {
                device = candidate;
                break;
            }
        }
    }
    ComPtr<CCaptureSource> source(new CCaptureSource(device));
    HRESULT hr = source->Init();
    if (FAILED(hr)) return hr;
    *ppSource = source.Detach();
    return S_OK;
}

} // namespace shim
