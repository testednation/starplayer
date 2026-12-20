#pragma once
#include "Common.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <deque>

// ============================================================================
// StarPlayer Media Foundation media source + byte-stream / scheme handlers
// ============================================================================
// Demuxes any container FFmpeg can open (local file, IMFByteStream, or a
// http/https/hls/dash/rtsp/rtmp/file URL) and exposes it to Media Foundation
// as an IMFMediaSource.
//
// DESIGN CHOICE -- compressed samples: streams deliver the demuxed,
// still-encoded packets (H.264/HEVC/AV1/VP9/... video, AAC/Opus/FLAC/...
// audio) as IMFSamples, exactly like Microsoft's own MP4/WMF sources. The
// pipeline then inserts a decoder MFT -- StarPlayer's own CStarMftVideoDecoder
// / CStarMftAudioDecoder (MftDecoder.h) accept these subtypes, and so do the
// inbox Microsoft decoders where present. Decoding inside the source instead
// would force NV12/PCM types, lose bitstream info (profile, extradata,
// clean points) and duplicate the decoder MFTs, so it is deliberately not done.
//
// Subtitle/data/attachment streams are skipped (not exposed in the
// presentation descriptor): MF has no widely-supported compressed-subtitle
// subtype a topology would route anywhere useful. Video + audio only.
//
// Threading: one mutex in the source serializes all AVFormatContext access.
// RequestSample reads packets on demand on the caller's thread (no worker
// thread); packets belonging to the other selected stream are queued.
// ============================================================================

// CLSIDs are defined in StarPlayerGUIDs.h (parent-owned). Declared extern here
// so this header also compiles before those DEFINE_GUIDs land; an extern
// declaration after the definition is equally valid.
extern const GUID CLSID_StarPlayerByteStreamHandler;
extern const GUID CLSID_StarPlayerSchemeHandler;

// mingw-w64's mfidl.h lacks IMFByteStreamHandler / IMFSchemeHandler (the MSVC
// SDK has them). Define them with their real IIDs when the SDK did not.
#ifndef __IMFByteStreamHandler_INTERFACE_DEFINED__
#define __IMFByteStreamHandler_INTERFACE_DEFINED__
MIDL_INTERFACE("bb420aa4-765b-4a1f-91fe-d6a8a143924c")
IMFByteStreamHandler : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE BeginCreateObject(
        IMFByteStream* pByteStream, LPCWSTR pwszURL, DWORD dwFlags,
        IPropertyStore* pProps, IUnknown** ppCancelCookie,
        IMFAsyncCallback* pCallback, IUnknown* punkState) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndCreateObject(
        IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType,
        IUnknown** ppObject) = 0;
    virtual HRESULT STDMETHODCALLTYPE CancelObjectCreation(
        IUnknown* pCancelCookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMaxNumberOfBytesRequiredForResolution(
        QWORD* pqwBytes) = 0;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(IMFByteStreamHandler, 0xbb420aa4, 0x765b, 0x4a1f, 0x91, 0xfe, 0xd6, 0xa8, 0xa1, 0x43, 0x92, 0x4c)
#endif
#endif // __IMFByteStreamHandler_INTERFACE_DEFINED__

#ifndef __IMFSchemeHandler_INTERFACE_DEFINED__
#define __IMFSchemeHandler_INTERFACE_DEFINED__
MIDL_INTERFACE("6d4c7b74-52a0-4bb7-b0db-55f29f47a668")
IMFSchemeHandler : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE BeginCreateObject(
        LPCWSTR pwszURL, DWORD dwFlags, IPropertyStore* pProps,
        IUnknown** ppCancelCookie, IMFAsyncCallback* pCallback,
        IUnknown* punkState) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndCreateObject(
        IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType,
        IUnknown** ppObject) = 0;
    virtual HRESULT STDMETHODCALLTYPE CancelObjectCreation(
        IUnknown* pCancelCookie) = 0;
};
#ifdef __CRT_UUID_DECL
__CRT_UUID_DECL(IMFSchemeHandler, 0x6d4c7b74, 0x52a0, 0x4bb7, 0xb0, 0xdb, 0x55, 0xf2, 0x9f, 0x47, 0xa6, 0x68)
#endif
#endif // __IMFSchemeHandler_INTERFACE_DEFINED__

// Declared in mfapi.h by the MSVC SDK; missing from mingw-w64's. A duplicate
// declaration is legal C++, so declare it unconditionally.
STDAPI MFCreateMediaEventQueue(IMFMediaEventQueue** ppMediaEventQueue);

class CStarMediaSource;

// ----------------------------------------------------------------------------
// One video or audio stream of a CStarMediaSource.
// ----------------------------------------------------------------------------
class CStarMediaStream : public IMFMediaStream {
    friend class CStarMediaSource;

private:
    LONG m_cRef;
    ComPtr<CStarMediaSource> m_source; // strong ref; broken by source Shutdown
    ComPtr<IMFMediaEventQueue> m_eventQueue;
    ComPtr<IMFStreamDescriptor> m_descriptor;
    int m_streamIndex;                 // AVStream index == stream identifier
    bool m_selected;
    bool m_eosSent;
    bool m_discontinuity;              // next sample gets Discontinuity attr
    std::deque<ComPtr<IUnknown>> m_pendingRequests; // RequestSample tokens

    void ShutdownStream();

public:
    CStarMediaStream(CStarMediaSource* pSource, int streamIndex,
                     IMFStreamDescriptor* pDescriptor);
    virtual ~CStarMediaStream();

    int StreamIndex() const { return m_streamIndex; }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IMFMediaEventGenerator
    IFACEMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
    IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    IFACEMETHODIMP EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override;
    IFACEMETHODIMP QueueEvent(MediaEventType met, REFGUID guidExtendedType,
                              HRESULT hrStatus, const PROPVARIANT* pvValue) override;

    // IMFMediaStream
    IFACEMETHODIMP GetMediaSource(IMFMediaSource** ppMediaSource) override;
    IFACEMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** ppStreamDescriptor) override;
    IFACEMETHODIMP RequestSample(IUnknown* pToken) override;
};

// ----------------------------------------------------------------------------
// The media source. Construct via the static factories (they open the input
// and build stream descriptors); handlers below wrap them for the resolver.
// ----------------------------------------------------------------------------
class CStarMediaSource : public IMFMediaSource, public IMFRateControl {
    friend class CStarMediaStream;

private:
    enum class State { Stopped, Started, Paused, Shutdown };

    LONG m_cRef;
    std::mutex m_lock; // guards everything below, incl. the AVFormatContext
    ComPtr<IMFMediaEventQueue> m_eventQueue;
    State m_state;
    bool m_startedOnce;
    bool m_eof;              // av_read_frame hit EOF for this segment
    bool m_sourceEosSent;
    float m_rate;
    BOOL m_thin;

    AVFormatContext* m_fmtCtx;
    AVIOContext* m_avioCtx;          // byte-stream mode only
    uint8_t* m_avioBuffer;           // owned by m_avioCtx after alloc
    ComPtr<IMFByteStream> m_byteStream; // kept alive for the AVIO callbacks
    int64_t m_duration100ns;         // -1 if unknown (live)
    bool m_seekable;

    std::vector<CStarMediaStream*> m_streams; // owned refs, released on Shutdown
    // Demuxed packets read while serving the other stream, by AVStream index.
    std::vector<std::deque<AVPacket*>> m_packetQueues;

    CStarMediaSource();
    virtual ~CStarMediaSource();

    HRESULT InitCommon(); // after m_fmtCtx is open: streams + descriptors
    HRESULT BuildStreamDescriptor(AVStream* avStream, IMFStreamDescriptor** ppDesc);
    void CloseInputLocked();
    void FlushQueuesLocked();
    CStarMediaStream* FindStreamLocked(int streamIndex);
    HRESULT DeliverSamplesLocked(CStarMediaStream* pStream);
    HRESULT QueueSampleLocked(CStarMediaStream* pStream, AVPacket* pkt, IUnknown* pToken);
    void CheckEndOfPresentationLocked();
    HRESULT QueueSourceEventLocked(MediaEventType met, const PROPVARIANT* pvValue);

public:
    // Open from an IMFByteStream (custom AVIOContext over Read/Seek/GetLength).
    static HRESULT CreateFromByteStream(IMFByteStream* pByteStream, LPCWSTR pwszURL,
                                        IMFMediaSource** ppSource);
    // Open from a URL/path via avformat_open_input (http/https/hls/dash/
    // rtsp/rtmp/file and anything else FFmpeg protocols support).
    static HRESULT CreateFromURL(LPCWSTR pwszURL, IMFMediaSource** ppSource);

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IMFMediaEventGenerator
    IFACEMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
    IFACEMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    IFACEMETHODIMP EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override;
    IFACEMETHODIMP QueueEvent(MediaEventType met, REFGUID guidExtendedType,
                              HRESULT hrStatus, const PROPVARIANT* pvValue) override;

    // IMFMediaSource
    IFACEMETHODIMP GetCharacteristics(DWORD* pdwCharacteristics) override;
    IFACEMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** ppPresentationDescriptor) override;
    IFACEMETHODIMP Start(IMFPresentationDescriptor* pPresentationDescriptor,
                         const GUID* pguidTimeFormat,
                         const PROPVARIANT* pvarStartPosition) override;
    IFACEMETHODIMP Stop() override;
    IFACEMETHODIMP Pause() override;
    IFACEMETHODIMP Shutdown() override;

    // IMFRateControl (rate is stored and reported; the demuxer itself is
    // pull-based, so pacing is the pipeline's job)
    IFACEMETHODIMP SetRate(BOOL fThin, float flRate) override;
    IFACEMETHODIMP GetRate(BOOL* pfThin, float* pflRate) override;
};

// ----------------------------------------------------------------------------
// Source-resolver handlers. Creation work is done synchronously inside
// BeginCreateObject; the result is wrapped in an IMFAsyncResult and the
// callback invoked via MFInvokeCallback, so EndCreateObject behaves exactly
// as for a truly asynchronous handler. CancelObjectCreation is therefore a
// no-op success (nothing is ever in flight to cancel).
// ----------------------------------------------------------------------------
class CStarByteStreamHandler : public IMFByteStreamHandler {
private:
    LONG m_cRef;

public:
    CStarByteStreamHandler();
    virtual ~CStarByteStreamHandler();
    static const GUID& Clsid() { return CLSID_StarPlayerByteStreamHandler; }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    IFACEMETHODIMP BeginCreateObject(IMFByteStream* pByteStream, LPCWSTR pwszURL,
                                     DWORD dwFlags, IPropertyStore* pProps,
                                     IUnknown** ppCancelCookie,
                                     IMFAsyncCallback* pCallback,
                                     IUnknown* punkState) override;
    IFACEMETHODIMP EndCreateObject(IMFAsyncResult* pResult,
                                   MF_OBJECT_TYPE* pObjectType,
                                   IUnknown** ppObject) override;
    IFACEMETHODIMP CancelObjectCreation(IUnknown* pCancelCookie) override;
    IFACEMETHODIMP GetMaxNumberOfBytesRequiredForResolution(QWORD* pqwBytes) override;
};

class CStarSchemeHandler : public IMFSchemeHandler {
private:
    LONG m_cRef;

public:
    CStarSchemeHandler();
    virtual ~CStarSchemeHandler();
    static const GUID& Clsid() { return CLSID_StarPlayerSchemeHandler; }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    IFACEMETHODIMP BeginCreateObject(LPCWSTR pwszURL, DWORD dwFlags,
                                     IPropertyStore* pProps,
                                     IUnknown** ppCancelCookie,
                                     IMFAsyncCallback* pCallback,
                                     IUnknown* punkState) override;
    IFACEMETHODIMP EndCreateObject(IMFAsyncResult* pResult,
                                   MF_OBJECT_TYPE* pObjectType,
                                   IUnknown** ppObject) override;
    IFACEMETHODIMP CancelObjectCreation(IUnknown* pCancelCookie) override;
};
