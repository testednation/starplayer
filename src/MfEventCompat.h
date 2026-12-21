#pragma once
// Own IMFMediaEvent / IMFAsyncResult: Wine's mfplat leaves
// MFCreateMediaEvent unimplemented (aborts the process), and the app-local
// shim must not depend on the real mfplat either. Semantics mirror the
// documented MFCreateMediaEvent / MFCreateAsyncResult behaviour.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <propvarutil.h>
#include <wrl/client.h>

namespace star_mf_compat {
using Microsoft::WRL::ComPtr;

class CStarMediaEvent : public IMFMediaEvent {
    LONG m_cRef = 1;
    MediaEventType m_type;
    GUID m_extended;
    HRESULT m_status;
    PROPVARIANT m_value;
    ComPtr<IMFAttributes> m_attrs;
public:
    CStarMediaEvent(MediaEventType type, REFGUID extended, HRESULT status,
                    const PROPVARIANT* value)
        : m_type(type), m_extended(extended), m_status(status) {
        PropVariantInit(&m_value);
        if (value) PropVariantCopy(&m_value, value);
        MFCreateAttributes(&m_attrs, 4);
    }
    ~CStarMediaEvent() { PropVariantClear(&m_value); }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAttributes) ||
            riid == __uuidof(IMFMediaEvent)) {
            *ppv = static_cast<IMFMediaEvent*>(this);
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
    IFACEMETHODIMP GetType(MediaEventType* pType) override {
        if (!pType) return E_POINTER;
        *pType = m_type;
        return S_OK;
    }
    IFACEMETHODIMP GetExtendedType(GUID* pGuid) override {
        if (!pGuid) return E_POINTER;
        *pGuid = m_extended;
        return S_OK;
    }
    IFACEMETHODIMP GetStatus(HRESULT* pStatus) override {
        if (!pStatus) return E_POINTER;
        *pStatus = m_status;
        return S_OK;
    }
    IFACEMETHODIMP GetValue(PROPVARIANT* pValue) override {
        if (!pValue) return E_POINTER;
        PropVariantInit(pValue);
        return PropVariantCopy(pValue, &m_value);
    }
#define STAR_EVT_FWD(sig, call) \
    IFACEMETHODIMP sig override { return m_attrs ? m_attrs->call : E_OUTOFMEMORY; }
    STAR_EVT_FWD(GetItem(REFGUID k, PROPVARIANT* v), GetItem(k, v))
    STAR_EVT_FWD(GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t), GetItemType(k, t))
    STAR_EVT_FWD(CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r), CompareItem(k, v, r))
    STAR_EVT_FWD(Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE t, BOOL* r), Compare(o, t, r))
    STAR_EVT_FWD(GetUINT32(REFGUID k, UINT32* v), GetUINT32(k, v))
    STAR_EVT_FWD(GetUINT64(REFGUID k, UINT64* v), GetUINT64(k, v))
    STAR_EVT_FWD(GetDouble(REFGUID k, double* v), GetDouble(k, v))
    STAR_EVT_FWD(GetGUID(REFGUID k, GUID* v), GetGUID(k, v))
    STAR_EVT_FWD(GetStringLength(REFGUID k, UINT32* v), GetStringLength(k, v))
    STAR_EVT_FWD(GetString(REFGUID k, LPWSTR s, UINT32 c, UINT32* l), GetString(k, s, c, l))
    STAR_EVT_FWD(GetAllocatedString(REFGUID k, LPWSTR* s, UINT32* l), GetAllocatedString(k, s, l))
    STAR_EVT_FWD(GetBlobSize(REFGUID k, UINT32* v), GetBlobSize(k, v))
    STAR_EVT_FWD(GetBlob(REFGUID k, UINT8* b, UINT32 c, UINT32* l), GetBlob(k, b, c, l))
    STAR_EVT_FWD(GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* l), GetAllocatedBlob(k, b, l))
    STAR_EVT_FWD(GetUnknown(REFGUID k, REFIID riid, void** ppv), GetUnknown(k, riid, ppv))
    STAR_EVT_FWD(SetItem(REFGUID k, REFPROPVARIANT v), SetItem(k, v))
    STAR_EVT_FWD(DeleteItem(REFGUID k), DeleteItem(k))
    STAR_EVT_FWD(DeleteAllItems(), DeleteAllItems())
    STAR_EVT_FWD(SetUINT32(REFGUID k, UINT32 v), SetUINT32(k, v))
    STAR_EVT_FWD(SetUINT64(REFGUID k, UINT64 v), SetUINT64(k, v))
    STAR_EVT_FWD(SetDouble(REFGUID k, double v), SetDouble(k, v))
    STAR_EVT_FWD(SetGUID(REFGUID k, REFGUID v), SetGUID(k, v))
    STAR_EVT_FWD(SetBlob(REFGUID k, const UINT8* b, UINT32 c), SetBlob(k, b, c))
    STAR_EVT_FWD(SetString(REFGUID k, LPCWSTR v), SetString(k, v))
    STAR_EVT_FWD(SetUnknown(REFGUID k, IUnknown* v), SetUnknown(k, v))
    STAR_EVT_FWD(LockStore(), LockStore())
    STAR_EVT_FWD(UnlockStore(), UnlockStore())
    STAR_EVT_FWD(GetCount(UINT32* v), GetCount(v))
    STAR_EVT_FWD(GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v), GetItemByIndex(i, k, v))
    STAR_EVT_FWD(CopyAllItems(IMFAttributes* d), CopyAllItems(d))
#undef STAR_EVT_FWD
};

class CStarAsyncResult : public IMFAsyncResult {
    LONG m_cRef = 1;
    ComPtr<IUnknown> m_object;
    ComPtr<IUnknown> m_state;
    HRESULT m_status = S_OK;
public:
    CStarAsyncResult(IUnknown* object, IUnknown* state)
        : m_object(object), m_state(state) {}
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAsyncResult)) {
            *ppv = static_cast<IMFAsyncResult*>(this);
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
    IFACEMETHODIMP GetState(IUnknown** ppState) override {
        if (!ppState) return E_POINTER;
        *ppState = m_state.Get();
        if (*ppState) (*ppState)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetStatus() override { return m_status; }
    IFACEMETHODIMP SetStatus(HRESULT status) override {
        m_status = status;
        return S_OK;
    }
    IFACEMETHODIMP GetObject(IUnknown** ppObject) override {
        if (!ppObject) return E_POINTER;
        *ppObject = m_object.Get();
        if (*ppObject) (*ppObject)->AddRef();
        return *ppObject ? S_OK : E_POINTER;
    }
    IUnknown* STDMETHODCALLTYPE GetStateNoAddRef() override { return m_state.Get(); }
};

inline HRESULT StarCreateMediaEvent(MediaEventType type, REFGUID extended,
                                    HRESULT status, const PROPVARIANT* value,
                                    IMFMediaEvent** ppEvent) {
    if (!ppEvent) return E_POINTER;
    auto* e = new (std::nothrow) CStarMediaEvent(type, extended, status, value);
    if (!e) return E_OUTOFMEMORY;
    *ppEvent = e;
    return S_OK;
}

inline HRESULT StarCreateAsyncResult(IUnknown* object, IMFAsyncCallback* /*callback*/,
                                     IUnknown* state, IMFAsyncResult** ppResult) {
    if (!ppResult) return E_POINTER;
    auto* r = new (std::nothrow) CStarAsyncResult(object, state);
    if (!r) return E_OUTOFMEMORY;
    *ppResult = r;
    return S_OK;
}

} // namespace star_mf_compat
