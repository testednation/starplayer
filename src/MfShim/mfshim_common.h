#pragma once
// ============================================================================
// StarPlayer app-local Media Foundation shim -- shared implementation
// ============================================================================
// Replacement subset of mfplat.dll / mf.dll / mfreadwrite.dll for machines
// where Media Foundation is missing or stripped: Windows N editions without
// the Media Feature Pack, some LTSC images, WinPE. The three shim DLLs are
// copied BESIDE the application (never into System32); the Windows loader
// then binds the app's mfplat/mf/mfreadwrite imports to these files.
//
// Each shim DLL links mfshim_common.cpp + its own mf*_shim.cpp:
//   mfplat.dll      = mfplat_shim.cpp      + mfshim_common.cpp
//                     + ../MftPerCodec.cpp (-DSTAR_MFT_PERCODEC_NO_MFTREGISTER)
//   mf.dll          = mf_shim.cpp          + mfshim_common.cpp
//                     + mf_session.cpp + mf_evr.cpp + mf_capture.cpp
//                       (media session/topology, EVR/SAR, capture)
//   mfreadwrite.dll = mfreadwrite_shim.cpp + mfshim_common.cpp
// plus FFmpeg (avformat/avcodec/avutil/swscale/swresample) and ole32/kernel32
// only. The shim must NEVER import mfplat/mf/mfreadwrite/mfuuid: that would
// reintroduce the dependency it exists to remove (and, for mfplat.dll,
// import from itself). All MF GUID constants are defined in
// mfshim_common.cpp via INITGUID from the SDK/mingw mf*.h headers, so no
// mfuuid.lib is needed either.
//
// Because each DLL carries its own copy of the common code, COM objects are
// identified across DLL boundaries by IID value only (normal COM), never by
// C++ RTTI. The one private cross-DLL interface (IShimDemuxAccess, used so
// mfreadwrite's source reader can adopt a media source created by mf.dll's
// resolver without re-opening the file) passes an opaque pointer to a
// ShimDemux whose layout is fixed by this header; all three DLLs must be
// built from the same source with the same compiler/ABI flags, which the
// parent CMake guarantees. A foreign IMFMediaSource (not created by this
// shim) is still readable: the source reader falls back to the public
// IMFMediaSource/IMFMediaStream event protocol.
//
// Honest scope: this is a playback/transcode subset, not Media Foundation.
// mf.dll implements the media-session/topology pipeline, EVR/SAR
// renderers and capture (mf_session/mf_evr/mf_capture.cpp); no DXVA
// hardware decode in the shim and no PlayReady/DRM. See README-MF-SHIM.md
// for the exact list matching the .def files.
// ============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/samplefmt.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

#ifdef __MINGW32__
// mingw-w64's guiddef.h references GUID_NULL (IID_NULL/CLSID_NULL macros)
// but declares it nowhere; the MSVC SDK declares it in guiddef.h. Defined
// once in mfshim_common.cpp.
extern const GUID GUID_NULL;
#endif

namespace shim {

// Module handle of whichever shim DLL this copy of the common code lives in
// (set by DllMain in mfshim_common.cpp). Used to locate StarPlayerShellExt.dll
// beside the shim for MFTEnumEx activation.
extern HMODULE g_shimModule;

// MFStartup/MFShutdown reference counting shared by the three DLLs' exports
// (each DLL counts its own; MFStartup is only exported by mfplat.dll).
HRESULT ShimStartup(ULONG version, DWORD flags);
HRESULT ShimShutdown();

// Minimal COM smart pointer (avoids a WRL dependency in the shim).
template <typename T>
class ComPtr {
    T* p_ = nullptr;
public:
    ComPtr() = default;
    explicit ComPtr(T* p) : p_(p) {}
    ComPtr(const ComPtr& o) : p_(o.p_) { if (p_) p_->AddRef(); }
    ComPtr(ComPtr&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    ~ComPtr() { if (p_) p_->Release(); }
    ComPtr& operator=(const ComPtr& o) {
        if (o.p_) o.p_->AddRef();
        if (p_) p_->Release();
        p_ = o.p_;
        return *this;
    }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) { if (p_) p_->Release(); p_ = o.p_; o.p_ = nullptr; }
        return *this;
    }
    ComPtr& operator=(T* p) {
        if (p) p->AddRef();
        if (p_) p_->Release();
        p_ = p;
        return *this;
    }
    T* Get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T** GetAddressOf() { return &p_; }
    T** ReleaseAndGetAddressOf() { Reset(); return &p_; }
    T* Detach() { T* t = p_; p_ = nullptr; return t; }
    void Reset() { if (p_) { p_->Release(); p_ = nullptr; } }
    template <typename U>
    HRESULT As(ComPtr<U>& out) const {
        out.Reset();
        return p_ ? p_->QueryInterface(__uuidof(U), (void**)out.GetAddressOf())
                  : E_POINTER;
    }
};

// Refcount base: objects start at 1 (the creator's reference).
struct RefCounted {
    virtual ~RefCounted() = default;
    std::atomic<LONG> ref{1};
    ULONG AddRef() { return (ULONG)++ref; }
    // Returns true when the caller should delete the object.
    bool ReleaseRef() { return --ref == 0; }
};

struct GuidLess {
    bool operator()(const GUID& a, const GUID& b) const {
        return memcmp(&a, &b, sizeof(GUID)) < 0;
    }
};

// ----------------------------------------------------------------------------
// IMFAttributes store shared by attributes/media-type/sample/descriptor/
// event/activate objects.
// ----------------------------------------------------------------------------
class AttrStore {
public:
    struct Value {
        MF_ATTRIBUTE_TYPE type = MF_ATTRIBUTE_UINT32;
        UINT32 u32 = 0;
        UINT64 u64 = 0;
        double dbl = 0;
        GUID guid = GUID_NULL;
        std::wstring str;
        std::vector<BYTE> blob;
        IUnknown* unk = nullptr; // owned reference
        ~Value() { if (unk) unk->Release(); }
        Value() = default;
        Value(const Value& o) { *this = o; }
        Value& operator=(const Value& o);
    };

    std::map<GUID, Value, GuidLess> items;
    mutable std::mutex lock;
    bool storeLocked = false;

    HRESULT GetItem(REFGUID key, PROPVARIANT* pValue);
    HRESULT GetItemType(REFGUID key, MF_ATTRIBUTE_TYPE* pType);
    HRESULT CompareItem(REFGUID key, REFPROPVARIANT value, BOOL* pbResult);
    HRESULT Compare(IMFAttributes* pTheirs, MF_ATTRIBUTES_MATCH_TYPE matchType, BOOL* pbResult);
    HRESULT GetUINT32(REFGUID key, UINT32* pValue);
    HRESULT GetUINT64(REFGUID key, UINT64* pValue);
    HRESULT GetDouble(REFGUID key, double* pValue);
    HRESULT GetGUID(REFGUID key, GUID* pValue);
    HRESULT GetStringLength(REFGUID key, UINT32* pcchLength);
    HRESULT GetString(REFGUID key, LPWSTR pwszValue, UINT32 cchBufSize, UINT32* pcchLength);
    HRESULT GetAllocatedString(REFGUID key, LPWSTR* ppwszValue, UINT32* pcchLength);
    HRESULT GetBlobSize(REFGUID key, UINT32* pcbBlobSize);
    HRESULT GetBlob(REFGUID key, UINT8* pBuf, UINT32 cbBufSize, UINT32* pcbBlobSize);
    HRESULT GetAllocatedBlob(REFGUID key, UINT8** ppBuf, UINT32* pcbSize);
    HRESULT GetUnknown(REFGUID key, REFIID riid, void** ppv);
    HRESULT SetItem(REFGUID key, REFPROPVARIANT value);
    HRESULT DeleteItem(REFGUID key);
    HRESULT DeleteAllItems();
    HRESULT SetUINT32(REFGUID key, UINT32 value);
    HRESULT SetUINT64(REFGUID key, UINT64 value);
    HRESULT SetDouble(REFGUID key, double value);
    HRESULT SetGUID(REFGUID key, REFGUID value);
    HRESULT SetString(REFGUID key, LPCWSTR value);
    HRESULT SetBlob(REFGUID key, const UINT8* pBuf, UINT32 cbBufSize);
    HRESULT SetUnknown(REFGUID key, IUnknown* pUnknown);
    HRESULT LockStore();
    HRESULT UnlockStore();
    HRESULT GetCount(UINT32* pcItems);
    HRESULT GetItemByIndex(UINT32 index, GUID* pguidKey, PROPVARIANT* pValue);
    HRESULT CopyAllItems(IMFAttributes* pDest);

    // Internal helpers (no HRESULT ceremony).
    bool Has(REFGUID key);
    bool TryGetGUID(REFGUID key, GUID& out);
    bool TryGetUINT32(REFGUID key, UINT32& out);
    bool TryGetUINT64(REFGUID key, UINT64& out);
    void CloneInto(AttrStore& dest);
};

// Declares the IMFAttributes overrides forwarding to a member `m_attrs`.
// The matching definitions are generated by SHIM_ATTRIBUTES_IMPL below.
#define SHIM_ATTRIBUTES_DECL \
    HRESULT STDMETHODCALLTYPE GetItem(REFGUID k, PROPVARIANT* v) override; \
    HRESULT STDMETHODCALLTYPE GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override; \
    HRESULT STDMETHODCALLTYPE CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override; \
    HRESULT STDMETHODCALLTYPE Compare(IMFAttributes* t, MF_ATTRIBUTES_MATCH_TYPE m, BOOL* r) override; \
    HRESULT STDMETHODCALLTYPE GetUINT32(REFGUID k, UINT32* v) override; \
    HRESULT STDMETHODCALLTYPE GetUINT64(REFGUID k, UINT64* v) override; \
    HRESULT STDMETHODCALLTYPE GetDouble(REFGUID k, double* v) override; \
    HRESULT STDMETHODCALLTYPE GetGUID(REFGUID k, GUID* v) override; \
    HRESULT STDMETHODCALLTYPE GetStringLength(REFGUID k, UINT32* v) override; \
    HRESULT STDMETHODCALLTYPE GetString(REFGUID k, LPWSTR v, UINT32 c, UINT32* l) override; \
    HRESULT STDMETHODCALLTYPE GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* l) override; \
    HRESULT STDMETHODCALLTYPE GetBlobSize(REFGUID k, UINT32* v) override; \
    HRESULT STDMETHODCALLTYPE GetBlob(REFGUID k, UINT8* b, UINT32 c, UINT32* s) override; \
    HRESULT STDMETHODCALLTYPE GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* s) override; \
    HRESULT STDMETHODCALLTYPE GetUnknown(REFGUID k, REFIID r, void** v) override; \
    HRESULT STDMETHODCALLTYPE SetItem(REFGUID k, REFPROPVARIANT v) override; \
    HRESULT STDMETHODCALLTYPE DeleteItem(REFGUID k) override; \
    HRESULT STDMETHODCALLTYPE DeleteAllItems() override; \
    HRESULT STDMETHODCALLTYPE SetUINT32(REFGUID k, UINT32 v) override; \
    HRESULT STDMETHODCALLTYPE SetUINT64(REFGUID k, UINT64 v) override; \
    HRESULT STDMETHODCALLTYPE SetDouble(REFGUID k, double v) override; \
    HRESULT STDMETHODCALLTYPE SetGUID(REFGUID k, REFGUID v) override; \
    HRESULT STDMETHODCALLTYPE SetString(REFGUID k, LPCWSTR v) override; \
    HRESULT STDMETHODCALLTYPE SetBlob(REFGUID k, const UINT8* b, UINT32 c) override; \
    HRESULT STDMETHODCALLTYPE SetUnknown(REFGUID k, IUnknown* v) override; \
    HRESULT STDMETHODCALLTYPE LockStore() override; \
    HRESULT STDMETHODCALLTYPE UnlockStore() override; \
    HRESULT STDMETHODCALLTYPE GetCount(UINT32* c) override; \
    HRESULT STDMETHODCALLTYPE GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override; \
    HRESULT STDMETHODCALLTYPE CopyAllItems(IMFAttributes* d) override

// Generates IMFAttributes forwarding definitions for a class with m_attrs.
#define SHIM_ATTRIBUTES_IMPL(Class) \
    HRESULT STDMETHODCALLTYPE Class::GetItem(REFGUID k, PROPVARIANT* v) { return m_attrs.GetItem(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) { return m_attrs.GetItemType(k, t); } \
    HRESULT STDMETHODCALLTYPE Class::CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) { return m_attrs.CompareItem(k, v, r); } \
    HRESULT STDMETHODCALLTYPE Class::Compare(IMFAttributes* t, MF_ATTRIBUTES_MATCH_TYPE m, BOOL* r) { return m_attrs.Compare(t, m, r); } \
    HRESULT STDMETHODCALLTYPE Class::GetUINT32(REFGUID k, UINT32* v) { return m_attrs.GetUINT32(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::GetUINT64(REFGUID k, UINT64* v) { return m_attrs.GetUINT64(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::GetDouble(REFGUID k, double* v) { return m_attrs.GetDouble(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::GetGUID(REFGUID k, GUID* v) { return m_attrs.GetGUID(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::GetStringLength(REFGUID k, UINT32* v) { return m_attrs.GetStringLength(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::GetString(REFGUID k, LPWSTR v, UINT32 c, UINT32* l) { return m_attrs.GetString(k, v, c, l); } \
    HRESULT STDMETHODCALLTYPE Class::GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* l) { return m_attrs.GetAllocatedString(k, v, l); } \
    HRESULT STDMETHODCALLTYPE Class::GetBlobSize(REFGUID k, UINT32* v) { return m_attrs.GetBlobSize(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::GetBlob(REFGUID k, UINT8* b, UINT32 c, UINT32* s) { return m_attrs.GetBlob(k, b, c, s); } \
    HRESULT STDMETHODCALLTYPE Class::GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* s) { return m_attrs.GetAllocatedBlob(k, b, s); } \
    HRESULT STDMETHODCALLTYPE Class::GetUnknown(REFGUID k, REFIID r, void** v) { return m_attrs.GetUnknown(k, r, v); } \
    HRESULT STDMETHODCALLTYPE Class::SetItem(REFGUID k, REFPROPVARIANT v) { return m_attrs.SetItem(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::DeleteItem(REFGUID k) { return m_attrs.DeleteItem(k); } \
    HRESULT STDMETHODCALLTYPE Class::DeleteAllItems() { return m_attrs.DeleteAllItems(); } \
    HRESULT STDMETHODCALLTYPE Class::SetUINT32(REFGUID k, UINT32 v) { return m_attrs.SetUINT32(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::SetUINT64(REFGUID k, UINT64 v) { return m_attrs.SetUINT64(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::SetDouble(REFGUID k, double v) { return m_attrs.SetDouble(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::SetGUID(REFGUID k, REFGUID v) { return m_attrs.SetGUID(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::SetString(REFGUID k, LPCWSTR v) { return m_attrs.SetString(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::SetBlob(REFGUID k, const UINT8* b, UINT32 c) { return m_attrs.SetBlob(k, b, c); } \
    HRESULT STDMETHODCALLTYPE Class::SetUnknown(REFGUID k, IUnknown* v) { return m_attrs.SetUnknown(k, v); } \
    HRESULT STDMETHODCALLTYPE Class::LockStore() { return m_attrs.LockStore(); } \
    HRESULT STDMETHODCALLTYPE Class::UnlockStore() { return m_attrs.UnlockStore(); } \
    HRESULT STDMETHODCALLTYPE Class::GetCount(UINT32* c) { return m_attrs.GetCount(c); } \
    HRESULT STDMETHODCALLTYPE Class::GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) { return m_attrs.GetItemByIndex(i, k, v); } \
    HRESULT STDMETHODCALLTYPE Class::CopyAllItems(IMFAttributes* d) { return m_attrs.CopyAllItems(d); }


#define SHIM_IUNKNOWN_DECL \
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override; \
    ULONG STDMETHODCALLTYPE AddRef() override; \
    ULONG STDMETHODCALLTYPE Release() override

// ----------------------------------------------------------------------------
// Core COM objects
// ----------------------------------------------------------------------------
class CAttributes : public IMFAttributes, public RefCounted {
    AttrStore m_attrs;
public:
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
};

class CMediaType : public IMFMediaType, public RefCounted {
    AttrStore m_attrs;
public:
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    HRESULT STDMETHODCALLTYPE GetMajorType(GUID* pguidMajorType) override;
    HRESULT STDMETHODCALLTYPE IsCompressedFormat(BOOL* pfCompressed) override;
    HRESULT STDMETHODCALLTYPE IsEqual(IMFMediaType* pIMediaType, DWORD* pdwFlags) override;
    HRESULT STDMETHODCALLTYPE GetRepresentation(GUID guidRepresentation, void** ppvRepresentation) override;
    HRESULT STDMETHODCALLTYPE FreeRepresentation(GUID guidRepresentation, void* pvRepresentation) override;
    AttrStore& Attrs() { return m_attrs; }
    HRESULT Clone(IMFMediaType** ppType);
};

class CBuffer : public IMFMediaBuffer, public IMF2DBuffer, public RefCounted {
    std::vector<BYTE> m_data;      // capacity = max length
    DWORD m_currentLength = 0;
    bool m_locked = false;
    // 2D view (MFCreate2DMediaBuffer); width/height/fourcc 0 = plain buffer.
    DWORD m_width = 0, m_height = 0, m_fourcc = 0;
    LONG m_pitch = 0;
    bool m_bottomUp = false;
public:
    explicit CBuffer(DWORD cbMaxLength);
    CBuffer(DWORD width, DWORD height, DWORD fourcc, BOOL bottomUp, DWORD cbTotal, LONG pitch);
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE Lock(BYTE** ppbBuffer, DWORD* pcbMaxLength, DWORD* pcbCurrentLength) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;
    HRESULT STDMETHODCALLTYPE GetCurrentLength(DWORD* pcbCurrentLength) override;
    HRESULT STDMETHODCALLTYPE SetCurrentLength(DWORD cbCurrentLength) override;
    HRESULT STDMETHODCALLTYPE GetMaxLength(DWORD* pcbMaxLength) override;
    HRESULT STDMETHODCALLTYPE Lock2D(BYTE** ppbScanline0, LONG* plPitch) override;
    HRESULT STDMETHODCALLTYPE Unlock2D() override;
    HRESULT STDMETHODCALLTYPE GetScanline0AndPitch(BYTE** pbScanline0, LONG* plPitch) override;
    HRESULT STDMETHODCALLTYPE IsContiguousFormat(BOOL* pfIsContiguous) override;
    HRESULT STDMETHODCALLTYPE GetContiguousLength(DWORD* pcbLength) override;
    HRESULT STDMETHODCALLTYPE ContiguousCopyTo(BYTE* pbDestBuffer, DWORD cbDestBuffer) override;
    HRESULT STDMETHODCALLTYPE ContiguousCopyFrom(const BYTE* pbSrcBuffer, DWORD cbSrcBuffer) override;
    bool Is2D() const { return m_width != 0; }
};

class CSample : public IMFSample, public RefCounted {
    AttrStore m_attrs;
    std::vector<ComPtr<IMFMediaBuffer>> m_buffers;
    DWORD m_flags = 0;
    LONGLONG m_time = 0;
    LONGLONG m_duration = 0;
    bool m_hasTime = false;
public:
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    HRESULT STDMETHODCALLTYPE GetSampleFlags(DWORD* pdwSampleFlags) override;
    HRESULT STDMETHODCALLTYPE SetSampleFlags(DWORD dwSampleFlags) override;
    HRESULT STDMETHODCALLTYPE GetSampleTime(LONGLONG* phnsSampleTime) override;
    HRESULT STDMETHODCALLTYPE SetSampleTime(LONGLONG hnsSampleTime) override;
    HRESULT STDMETHODCALLTYPE GetSampleDuration(LONGLONG* phnsSampleDuration) override;
    HRESULT STDMETHODCALLTYPE SetSampleDuration(LONGLONG hnsSampleDuration) override;
    HRESULT STDMETHODCALLTYPE GetBufferCount(DWORD* pdwBufferCount) override;
    HRESULT STDMETHODCALLTYPE GetBufferByIndex(DWORD dwIndex, IMFMediaBuffer** ppBuffer) override;
    HRESULT STDMETHODCALLTYPE ConvertToContiguousBuffer(IMFMediaBuffer** ppBuffer) override;
    HRESULT STDMETHODCALLTYPE AddBuffer(IMFMediaBuffer* pBuffer) override;
    HRESULT STDMETHODCALLTYPE RemoveBufferByIndex(DWORD dwIndex) override;
    HRESULT STDMETHODCALLTYPE RemoveAllBuffers() override;
    HRESULT STDMETHODCALLTYPE GetTotalLength(DWORD* pcbTotalLength) override;
    HRESULT STDMETHODCALLTYPE CopyToBuffer(IMFMediaBuffer* pBuffer) override;
};

// File-backed or IStream-backed IMFByteStream.
class CByteStream : public IMFByteStream, public RefCounted {
    HANDLE m_file = INVALID_HANDLE_VALUE; // owned when valid
    ComPtr<IStream> m_stream;             // or this
    bool m_readable = true, m_writable = false, m_seekable = true;
    bool m_closed = false;
    std::mutex m_lock;
    HRESULT ReadLocked(BYTE* pb, ULONG cb, ULONG* pcbRead);
    HRESULT WriteLocked(const BYTE* pb, ULONG cb, ULONG* pcbWritten);
public:
    CByteStream(HANDLE file, bool readable, bool writable);
    explicit CByteStream(IStream* stream);
    ~CByteStream();
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetCapabilities(DWORD* pdwCapabilities) override;
    HRESULT STDMETHODCALLTYPE GetLength(QWORD* pqwLength) override;
    HRESULT STDMETHODCALLTYPE SetLength(QWORD qwLength) override;
    HRESULT STDMETHODCALLTYPE GetCurrentPosition(QWORD* pqwPosition) override;
    HRESULT STDMETHODCALLTYPE SetCurrentPosition(QWORD qwPosition) override;
    HRESULT STDMETHODCALLTYPE IsEndOfStream(BOOL* pfEndOfStream) override;
    HRESULT STDMETHODCALLTYPE Read(BYTE* pb, ULONG cb, ULONG* pcbRead) override;
    HRESULT STDMETHODCALLTYPE BeginRead(BYTE* pb, ULONG cb, IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    HRESULT STDMETHODCALLTYPE EndRead(IMFAsyncResult* pResult, ULONG* pcbRead) override;
    HRESULT STDMETHODCALLTYPE Write(const BYTE* pb, ULONG cb, ULONG* pcbWritten) override;
    HRESULT STDMETHODCALLTYPE BeginWrite(const BYTE* pb, ULONG cb, IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    HRESULT STDMETHODCALLTYPE EndWrite(IMFAsyncResult* pResult, ULONG* pcbWritten) override;
    HRESULT STDMETHODCALLTYPE Seek(MFBYTESTREAM_SEEK_ORIGIN SeekOrigin, LONGLONG llSeekOffset, DWORD dwSeekFlags, QWORD* pqwCurrentPosition) override;
    HRESULT STDMETHODCALLTYPE Flush() override;
    HRESULT STDMETHODCALLTYPE Close() override;
};

class CAsyncResult : public IMFAsyncResult, public RefCounted {
    ComPtr<IUnknown> m_object;
    ComPtr<IMFAsyncCallback> m_callback;
    ComPtr<IUnknown> m_state;
    HRESULT m_status = S_OK;
public:
    // Extra payload slots used by byte-stream / resolver async operations.
    ULONG bytesTransferred = 0;
    MF_OBJECT_TYPE objectType = MF_OBJECT_MEDIASOURCE;
    CAsyncResult(IUnknown* object, IMFAsyncCallback* callback, IUnknown* state);
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetState(IUnknown** ppunkState) override;
    HRESULT STDMETHODCALLTYPE GetStatus() override;
    HRESULT STDMETHODCALLTYPE SetStatus(HRESULT hrStatus) override;
    HRESULT STDMETHODCALLTYPE GetObject(IUnknown** ppObject) override;
    IUnknown* STDMETHODCALLTYPE GetStateNoAddRef() override;
    IMFAsyncCallback* Callback() const { return m_callback.Get(); }
};

// Invoke pResult's callback on a detached worker thread (real MF never
// invokes async callbacks inline on the caller's thread).
void InvokeCallbackAsync(CAsyncResult* result);

class CMediaEvent : public IMFMediaEvent, public RefCounted {
    AttrStore m_attrs;
    MediaEventType m_type;
    GUID m_extendedType;
    HRESULT m_status;
    PROPVARIANT m_value;
public:
    CMediaEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                const PROPVARIANT* value);
    ~CMediaEvent();
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    HRESULT STDMETHODCALLTYPE GetType(MediaEventType* pmet) override;
    HRESULT STDMETHODCALLTYPE GetExtendedType(GUID* pguidExtendedType) override;
    HRESULT STDMETHODCALLTYPE GetStatus(HRESULT* phrStatus) override;
    HRESULT STDMETHODCALLTYPE GetValue(PROPVARIANT* pvValue) override;
};

class CEventQueue : public IMFMediaEventQueue, public RefCounted {
    std::mutex m_lock;
    std::condition_variable m_cv;
    std::deque<ComPtr<IMFMediaEvent>> m_events;
    struct PendingCallback {
        ComPtr<IMFAsyncCallback> callback;
        ComPtr<IUnknown> state;
    };
    std::deque<PendingCallback> m_pending;
    bool m_shutdown = false;
    // Deliver queued events to pending callbacks; call with m_lock held,
    // returns callbacks to invoke after unlocking.
    std::vector<ComPtr<CAsyncResult>> DrainLocked();
public:
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override;
    HRESULT STDMETHODCALLTYPE QueueEvent(IMFMediaEvent* pEvent) override;
    HRESULT STDMETHODCALLTYPE QueueEventParamVar(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, const PROPVARIANT* pvValue) override;
    HRESULT STDMETHODCALLTYPE QueueEventParamUnk(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, IUnknown* pUnk) override;
    HRESULT STDMETHODCALLTYPE Shutdown() override;
    // IMFMediaEventGenerator::QueueEvent shape.
    HRESULT QueueEventParams(MediaEventType met, REFGUID extended, HRESULT status,
                             const PROPVARIANT* value);
};

class CMediaTypeHandler : public IMFMediaTypeHandler, public RefCounted {
    std::vector<ComPtr<IMFMediaType>> m_types;
    ComPtr<IMFMediaType> m_current;
public:
    explicit CMediaTypeHandler(std::vector<ComPtr<IMFMediaType>> types);
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(IMFMediaType* pMediaType, IMFMediaType** ppMediaType) override;
    HRESULT STDMETHODCALLTYPE GetMediaTypeCount(DWORD* pdwTypeCount) override;
    HRESULT STDMETHODCALLTYPE GetMediaTypeByIndex(DWORD dwIndex, IMFMediaType** ppType) override;
    HRESULT STDMETHODCALLTYPE SetCurrentMediaType(IMFMediaType* pMediaType) override;
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(IMFMediaType** ppMediaType) override;
    HRESULT STDMETHODCALLTYPE GetMajorType(GUID* pguidMajorType) override;
};

class CStreamDescriptor : public IMFStreamDescriptor, public RefCounted {
    AttrStore m_attrs;
    DWORD m_id;
    ComPtr<CMediaTypeHandler> m_handler;
public:
    CStreamDescriptor(DWORD id, std::vector<ComPtr<IMFMediaType>> types);
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    HRESULT STDMETHODCALLTYPE GetStreamIdentifier(DWORD* pdwStreamIdentifier) override;
    HRESULT STDMETHODCALLTYPE GetMediaTypeHandler(IMFMediaTypeHandler** ppMediaTypeHandler) override;
};

class CPresentationDescriptor : public IMFPresentationDescriptor, public RefCounted {
    AttrStore m_attrs;
    std::vector<ComPtr<IMFStreamDescriptor>> m_streams;
    std::vector<bool> m_selected;
public:
    CPresentationDescriptor(std::vector<ComPtr<IMFStreamDescriptor>> streams,
                            std::vector<bool> selected);
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    HRESULT STDMETHODCALLTYPE GetStreamDescriptorCount(DWORD* pdwDescriptorCount) override;
    HRESULT STDMETHODCALLTYPE GetStreamDescriptorByIndex(DWORD dwIndex, BOOL* pfSelected, IMFStreamDescriptor** ppDescriptor) override;
    HRESULT STDMETHODCALLTYPE SelectStream(DWORD dwDescriptorIndex) override;
    HRESULT STDMETHODCALLTYPE DeselectStream(DWORD dwDescriptorIndex) override;
    HRESULT STDMETHODCALLTYPE Clone(IMFPresentationDescriptor** ppPresentationDescriptor) override;
    bool IsSelected(DWORD index) const {
        return index < m_selected.size() && m_selected[index];
    }
};

// ----------------------------------------------------------------------------
// FFmpeg demux core shared by the media source and the source reader.
// ----------------------------------------------------------------------------
struct ShimStreamInfo {
    int avIndex = -1;                 // AVStream index
    bool video = false;
    bool audio = false;
    AVCodecID codecId = AV_CODEC_ID_NONE;
    ComPtr<IMFMediaType> nativeType;  // compressed (or raw) native type
};

struct ShimDemux {
    std::mutex lock;                  // serializes all AVFormatContext use
    AVFormatContext* fmt = nullptr;
    AVIOContext* avio = nullptr;      // byte-stream mode only
    uint8_t* avioBuffer = nullptr;
    ComPtr<IMFByteStream> byteStream; // kept alive for AVIO callbacks
    std::vector<ShimStreamInfo> streams; // exposed (video/audio) streams only
    std::vector<std::deque<AVPacket*>> queues; // per AVStream index
    bool eof = false;
    bool seekable = false;
    int64_t duration100ns = -1;       // -1 = unknown/live
    std::wstring url;

    ~ShimDemux();
    void CloseLocked();
    void FlushQueuesLocked();
    // Next packet for an exposed stream, or nullptr at EOF. Packets for
    // other exposed streams are queued; packets for unexposed streams are
    // dropped. wantAvIndex < 0 = any exposed stream. Caller holds lock.
    // Returned packet is owned by the caller (av_packet_free).
    AVPacket* NextPacketLocked(int wantAvIndex, const std::vector<bool>* selectedByAvIndex);
    HRESULT SeekLocked(int64_t position100ns);
    int ExposedIndexForAvIndex(int avIndex) const;
};

HRESULT OpenDemuxFromUrl(const wchar_t* url, std::shared_ptr<ShimDemux>& out);
HRESULT OpenDemuxFromByteStream(IMFByteStream* stream, const wchar_t* urlHint,
                                std::shared_ptr<ShimDemux>& out);

// Subtype <-> codec mapping. Subtype GUIDs mirror MftDecoder.cpp /
// MftPerCodec.cpp so samples/types produced here are accepted by the
// StarPlayer decoder MFTs and by MFTEnumEx family matching.
GUID SubtypeForCodecId(AVCodecID codecId, bool video);
AVCodecID CodecIdForSubtype(REFGUID subtype, bool* isVideo);
bool IsRawSubtype(REFGUID subtype); // NV12/RGB32/PCM/Float etc.
HRESULT BuildNativeMediaType(AVStream* stream, IMFMediaType** ppType);
HRESULT CloneMediaType(IMFMediaType* type, IMFMediaType** ppClone);
HRESULT MakeSampleFromPacket(AVPacket* pkt, AVRational timeBase, IMFSample** ppSample);
int64_t RescaleTo100ns(int64_t value, AVRational timeBase);
int64_t RescaleFrom100ns(int64_t value100ns, AVRational timeBase);
std::string WideToUtf8(const wchar_t* wide);
std::wstring Utf8ToWide(const char* utf8);

// Private interface letting mfreadwrite adopt a shim media source's demux.
// IID is a StarPlayer-private GUID (family xx=0x10, previously free).
// {9B4E2A11-7C3F-4D88-A612-3E91F0B4C810}
struct IShimDemuxAccess : IUnknown {
    virtual std::shared_ptr<ShimDemux>* STDMETHODCALLTYPE GetDemuxSlot() = 0;
};
extern const IID IID_IShimDemuxAccess;

// ----------------------------------------------------------------------------
// Media source (mf.dll resolver + MFCreateSourceReaderFromMediaSource)
// ----------------------------------------------------------------------------
class CMediaSource;
class CMediaStream : public IMFMediaStream, public RefCounted {
    friend class CMediaSource;
    ComPtr<CMediaSource> m_source;
    ComPtr<CEventQueue> m_queue;
    ComPtr<IMFStreamDescriptor> m_descriptor;
    int m_exposedIndex = -1;
    bool m_selected = false;
    bool m_eosSent = false;
    std::deque<ComPtr<IUnknown>> m_tokens;
public:
    CMediaStream(CMediaSource* source, int exposedIndex, IMFStreamDescriptor* descriptor);
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override;
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, const PROPVARIANT* pvValue) override;
    HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource** ppMediaSource) override;
    HRESULT STDMETHODCALLTYPE GetStreamDescriptor(IMFStreamDescriptor** ppStreamDescriptor) override;
    HRESULT STDMETHODCALLTYPE RequestSample(IUnknown* pToken) override;
};

class CMediaSource : public IMFMediaSource, public IShimDemuxAccess, public RefCounted {
    friend class CMediaStream;
    std::shared_ptr<ShimDemux> m_demux;
    ComPtr<CEventQueue> m_queue;
    std::vector<ComPtr<CMediaStream>> m_streams;
    ComPtr<CPresentationDescriptor> m_presentation;
    enum class State { Stopped, Started, Paused, Shutdown } m_state = State::Stopped;
    bool m_startedOnce = false;
    std::mutex m_lock;
    HRESULT DeliverLocked(CMediaStream* stream); // m_lock + demux lock held
    void CheckEndOfPresentationLocked();
public:
    explicit CMediaSource(std::shared_ptr<ShimDemux> demux);
    ~CMediaSource();
    HRESULT Init();
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override;
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, const PROPVARIANT* pvValue) override;
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* pdwCharacteristics) override;
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(IMFPresentationDescriptor** ppPresentationDescriptor) override;
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor* pPresentationDescriptor, const GUID* pguidTimeFormat, const PROPVARIANT* pvarStartPosition) override;
    HRESULT STDMETHODCALLTYPE Stop() override;
    HRESULT STDMETHODCALLTYPE Pause() override;
    HRESULT STDMETHODCALLTYPE Shutdown() override;
    std::shared_ptr<ShimDemux>* STDMETHODCALLTYPE GetDemuxSlot() override { return &m_demux; }
};

HRESULT CreateMediaSource(std::shared_ptr<ShimDemux> demux, IMFMediaSource** ppSource);

// Source resolver (mf.dll). CreateObjectFromURL/ByteStream return a shim
// IMFMediaSource (compressed samples; see CMediaSource).
class CSourceResolver : public IMFSourceResolver, public RefCounted {
public:
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE CreateObjectFromURL(LPCWSTR pwszURL, DWORD dwFlags, IPropertyStore* pProps, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) override;
    HRESULT STDMETHODCALLTYPE CreateObjectFromByteStream(IMFByteStream* pByteStream, LPCWSTR pwszURL, DWORD dwFlags, IPropertyStore* pProps, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) override;
    HRESULT STDMETHODCALLTYPE BeginCreateObjectFromURL(LPCWSTR pwszURL, DWORD dwFlags, IPropertyStore* pProps, IUnknown** ppIUnknownCancelCookie, IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    HRESULT STDMETHODCALLTYPE EndCreateObjectFromURL(IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) override;
    HRESULT STDMETHODCALLTYPE BeginCreateObjectFromByteStream(IMFByteStream* pByteStream, LPCWSTR pwszURL, DWORD dwFlags, IPropertyStore* pProps, IUnknown** ppIUnknownCancelCookie, IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    HRESULT STDMETHODCALLTYPE EndCreateObjectFromByteStream(IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) override;
    HRESULT STDMETHODCALLTYPE CancelObjectCreation(IUnknown* pIUnknownCancelCookie) override;
};

// ----------------------------------------------------------------------------
// Source reader / sink writer (mfreadwrite.dll)
// ----------------------------------------------------------------------------
class CSourceReader : public IMFSourceReader, public RefCounted {
    struct StreamState {
        ShimStreamInfo info;              // demux mode
        ComPtr<IMFMediaType> nativeType;  // both modes
        ComPtr<IMFMediaType> currentType; // null = native passthrough
        bool selected = true;
        bool video = false;
        bool decode = false;              // currentType is raw NV12/RGB32/PCM/Float
        // Decoder state (decode mode).
        AVCodecContext* dec = nullptr;
        SwsContext* sws = nullptr;
        SwrContext* swr = nullptr;
        std::deque<ComPtr<IMFSample>> decodedQueue;
        bool decoderFlushed = false;
        bool foreignEos = false;       // foreign-source mode
        bool foreignRequested = false; // foreign-source mode
        ~StreamState();
        void CloseDecoder();
    };
    struct PendingPacket {
        int exposedIndex = -1;
        std::vector<BYTE> data;
        int64_t time100ns = 0;
        int64_t duration100ns = 0;
        bool keyframe = false;
    };

    std::shared_ptr<ShimDemux> m_demux;   // demux mode (own or adopted)
    ComPtr<IMFMediaSource> m_source;      // foreign-source mode
    ComPtr<IMFPresentationDescriptor> m_foreignPd;
    std::vector<ComPtr<IMFMediaStream>> m_foreignStreams;
    std::vector<std::unique_ptr<StreamState>> m_streams;
    std::vector<std::deque<PendingPacket>> m_pending; // per exposed stream
    bool m_eof = false;
    std::mutex m_lock;

    HRESULT InitFromDemux();
    HRESULT InitFromForeignSource(IMFMediaSource* source);
    int ResolveStreamIndex(DWORD index, bool forRead); // -1 invalid, -2 any
    // Fetch one compressed packet into m_pending (any selected stream, or a
    // specific one). Returns S_OK, S_FALSE at EOF, or an error.
    HRESULT PumpOnePacket(int wantExposedIndex);
    HRESULT OpenDecoder(StreamState& st);
    HRESULT DecodePacket(StreamState& st, const PendingPacket& pkt);
    HRESULT FlushDecoder(StreamState& st);
    HRESULT MakeDecodedSample(StreamState& st, AVFrame* frame, IMFSample** ppSample);
public:
    CSourceReader() = default;
    ~CSourceReader();
    static HRESULT CreateFromDemux(std::shared_ptr<ShimDemux> demux, IMFSourceReader** ppReader);
    static HRESULT CreateFromMediaSource(IMFMediaSource* source, IMFSourceReader** ppReader);
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetStreamSelection(DWORD index, BOOL* selected) override;
    HRESULT STDMETHODCALLTYPE SetStreamSelection(DWORD index, BOOL selected) override;
    HRESULT STDMETHODCALLTYPE GetNativeMediaType(DWORD index, DWORD typeindex, IMFMediaType** type) override;
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(DWORD index, IMFMediaType** type) override;
    HRESULT STDMETHODCALLTYPE SetCurrentMediaType(DWORD index, DWORD* reserved, IMFMediaType* type) override;
    HRESULT STDMETHODCALLTYPE SetCurrentPosition(REFGUID format, REFPROPVARIANT position) override;
    HRESULT STDMETHODCALLTYPE ReadSample(DWORD index, DWORD flags, DWORD* actualindex, DWORD* sampleflags, LONGLONG* timestamp, IMFSample** sample) override;
    HRESULT STDMETHODCALLTYPE Flush(DWORD index) override;
    HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD index, REFGUID service, REFIID riid, void** object) override;
    HRESULT STDMETHODCALLTYPE GetPresentationAttribute(DWORD index, REFGUID guid, PROPVARIANT* attr) override;
};

class CSinkWriter : public IMFSinkWriter, public RefCounted {
    struct StreamState {
        ComPtr<IMFMediaType> targetType; // AddStream type (encoded output)
        ComPtr<IMFMediaType> inputType;  // SetInputMediaType type
        bool video = false;
        bool encode = false;             // raw input -> encode; else stream-copy
        AVStream* avStream = nullptr;
        AVCodecContext* enc = nullptr;
        SwsContext* sws = nullptr;
        SwrContext* swr = nullptr;
        void* audioFifo = nullptr;       // AVAudioFifo*
        int64_t nextPts = 0;             // encoder timebase units
        int64_t lastDts100ns = INT64_MIN; // stream-copy DTS synthesis
        int64_t lastDuration100ns = 0;
        uint64_t samplesWritten = 0;
        uint64_t bytesWritten = 0;
        ~StreamState();
    };
    std::wstring m_url;
    ComPtr<IMFByteStream> m_byteStream;  // custom AVIO output when set
    AVFormatContext* m_fmt = nullptr;
    AVIOContext* m_avio = nullptr;
    uint8_t* m_avioBuffer = nullptr;
    std::vector<std::unique_ptr<StreamState>> m_streams;
    bool m_writing = false;
    bool m_finalized = false;
    std::mutex m_lock;
    HRESULT OpenOutputLocked();
    HRESULT WriteEncodedFrameLocked(StreamState& st, AVFrame* frame);
    HRESULT FlushEncoderLocked(StreamState& st);
public:
    CSinkWriter(const wchar_t* url, IMFByteStream* byteStream);
    ~CSinkWriter();
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE AddStream(IMFMediaType* type, DWORD* index) override;
    HRESULT STDMETHODCALLTYPE SetInputMediaType(DWORD index, IMFMediaType* type, IMFAttributes* parameters) override;
    HRESULT STDMETHODCALLTYPE BeginWriting() override;
    HRESULT STDMETHODCALLTYPE WriteSample(DWORD index, IMFSample* sample) override;
    HRESULT STDMETHODCALLTYPE SendStreamTick(DWORD index, LONGLONG timestamp) override;
    HRESULT STDMETHODCALLTYPE PlaceMarker(DWORD index, void* context) override;
    HRESULT STDMETHODCALLTYPE NotifyEndOfSegment(DWORD index) override;
    HRESULT STDMETHODCALLTYPE Flush(DWORD index) override;
    HRESULT STDMETHODCALLTYPE Finalize() override;
    HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD index, REFGUID service, REFIID riid, void** object) override;
    HRESULT STDMETHODCALLTYPE GetStatistics(DWORD index, MF_SINK_WRITER_STATISTICS* stats) override;
};

// ----------------------------------------------------------------------------
// MFT activation / local registration / sample copier (mfplat.dll / mf.dll)
// ----------------------------------------------------------------------------
struct LocalMft {
    GUID category = GUID_NULL;
    std::wstring name;
    UINT32 flags = 0;
    std::vector<MFT_REGISTER_TYPE_INFO> inputTypes;
    std::vector<MFT_REGISTER_TYPE_INFO> outputTypes;
    ComPtr<IClassFactory> factory; // MFTRegisterLocal
    CLSID clsid = GUID_NULL;       // MFTRegisterLocalByCLSID (factory null)
    bool hasClsid = false;
};
std::mutex& LocalMftLock();
std::vector<LocalMft>& LocalMfts();

class CActivate : public IMFActivate, public RefCounted {
    AttrStore m_attrs;
    ComPtr<IClassFactory> m_factory; // local MFT, or null for CLSID activation
    CLSID m_clsid = GUID_NULL;
    bool m_hasClsid = false;
    ComPtr<IUnknown> m_object;       // last activated object (for ShutdownObject)
public:
    CActivate(IClassFactory* factory, const CLSID* clsid, const wchar_t* friendlyName);
    SHIM_IUNKNOWN_DECL;
    SHIM_ATTRIBUTES_DECL;
    HRESULT STDMETHODCALLTYPE ActivateObject(REFIID riid, void** ppv) override;
    HRESULT STDMETHODCALLTYPE ShutdownObject() override;
    HRESULT STDMETHODCALLTYPE DetachObject() override;
};

// Load StarPlayerShellExt.dll beside this shim DLL (then beside the exe,
// then the normal search path) and create clsid via its DllGetClassObject.
HRESULT CreateViaShellExt(REFCLSID clsid, REFIID riid, void** ppv);

class CSampleCopierMft : public IMFTransform, public RefCounted {
    ComPtr<IMFMediaType> m_inputType;
    ComPtr<IMFMediaType> m_outputType;
    ComPtr<IMFSample> m_pending;
    std::mutex m_lock;
public:
    SHIM_IUNKNOWN_DECL;
    HRESULT STDMETHODCALLTYPE GetStreamLimits(DWORD* a, DWORD* b, DWORD* c, DWORD* d) override;
    HRESULT STDMETHODCALLTYPE GetStreamCount(DWORD* a, DWORD* b) override;
    HRESULT STDMETHODCALLTYPE GetStreamIDs(DWORD a, DWORD* b, DWORD c, DWORD* d) override;
    HRESULT STDMETHODCALLTYPE GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO* info) override;
    HRESULT STDMETHODCALLTYPE GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO* info) override;
    HRESULT STDMETHODCALLTYPE GetAttributes(IMFAttributes** attributes) override;
    HRESULT STDMETHODCALLTYPE GetInputStreamAttributes(DWORD id, IMFAttributes** attributes) override;
    HRESULT STDMETHODCALLTYPE GetOutputStreamAttributes(DWORD id, IMFAttributes** attributes) override;
    HRESULT STDMETHODCALLTYPE DeleteInputStream(DWORD id) override;
    HRESULT STDMETHODCALLTYPE AddInputStreams(DWORD streams, DWORD* ids) override;
    HRESULT STDMETHODCALLTYPE GetInputAvailableType(DWORD id, DWORD index, IMFMediaType** type) override;
    HRESULT STDMETHODCALLTYPE GetOutputAvailableType(DWORD id, DWORD index, IMFMediaType** type) override;
    HRESULT STDMETHODCALLTYPE SetInputType(DWORD id, IMFMediaType* type, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE SetOutputType(DWORD id, IMFMediaType* type, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetInputCurrentType(DWORD id, IMFMediaType** type) override;
    HRESULT STDMETHODCALLTYPE GetOutputCurrentType(DWORD id, IMFMediaType** type) override;
    HRESULT STDMETHODCALLTYPE GetInputStatus(DWORD id, DWORD* flags) override;
    HRESULT STDMETHODCALLTYPE GetOutputStatus(DWORD* flags) override;
    HRESULT STDMETHODCALLTYPE SetOutputBounds(LONGLONG lower, LONGLONG upper) override;
    HRESULT STDMETHODCALLTYPE ProcessEvent(DWORD id, IMFMediaEvent* event) override;
    HRESULT STDMETHODCALLTYPE ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR param) override;
    HRESULT STDMETHODCALLTYPE ProcessInput(DWORD id, IMFSample* sample, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER* samples, DWORD* status) override;
};

// Factories used by the three mf*_shim.cpp export layers.
HRESULT CreateAttributes(IMFAttributes** ppAttributes);
HRESULT CreateMediaType(IMFMediaType** ppType);
HRESULT CreateSample(IMFSample** ppSample);
HRESULT CreateMemoryBuffer(DWORD cbMaxLength, DWORD cbAlignment, IMFMediaBuffer** ppBuffer);
HRESULT Create2DBuffer(DWORD width, DWORD height, DWORD fourcc, BOOL bottomUp, IMFMediaBuffer** ppBuffer);
HRESULT CreatePresentationDescriptor(DWORD count, IMFStreamDescriptor** descriptors,
                                     IMFPresentationDescriptor** ppDescriptor);
HRESULT CreateStreamDescriptor(DWORD id, DWORD count, IMFMediaType** types,
                               IMFStreamDescriptor** ppDescriptor);
HRESULT CreateEventQueue(IMFMediaEventQueue** ppQueue);
HRESULT CreateAsyncResult(IUnknown* object, IMFAsyncCallback* callback,
                          IUnknown* state, IMFAsyncResult** ppResult);
HRESULT InvokeCallback(IMFAsyncResult* result);
HRESULT GetStrideForBitmapInfoHeader(DWORD format, DWORD width, LONG* pStride);
HRESULT CalculateImageSize(REFGUID subtype, UINT32 width, UINT32 height, UINT32* pcbImageSize);

} // namespace shim
