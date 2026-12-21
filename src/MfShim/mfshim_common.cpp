// StarPlayer app-local MF shim -- shared implementation. See mfshim_common.h.
// INITGUID must precede the mf*.h includes (via mfshim_common.h) so every MF
// GUID constant is defined in this TU: the shim links no mfuuid.lib and
// imports nothing from the real mfplat/mf/mfreadwrite.
#define INITGUID
#include "mfshim_common.h"

#include <algorithm>
#include <cstring>
#include <thread>

extern "C" {
#include <libavutil/audio_fifo.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}

#ifdef __MINGW32__
const GUID GUID_NULL = { 0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0} };
// mingw's INITGUID headers define the MF IIDs but not IID_IUnknown (that
// normally comes from libuuid.a); define it here so the shim needs no
// uuid/mfuuid import library at all. Do not link uuid.lib into the shim
// DLLs. (MSVC: INITGUID/uuid.lib provides it, hence the mingw guard.)
const IID IID_IUnknown =
    { 0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46} };
#endif

namespace shim {

HMODULE g_shimModule = nullptr;

// {9B4E2A11-7C3F-4D88-A612-3E91F0B4C810} -- xx=0x10 was free in the
// StarPlayer GUID family; reserved here for the shim-private demux access.
const IID IID_IShimDemuxAccess =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x10} };

namespace {
std::atomic<LONG> g_startupCount{0};
}

HRESULT ShimStartup(ULONG /*version*/, DWORD /*flags*/) {
    if (++g_startupCount == 1) {
        avformat_network_init();
    }
    return S_OK;
}

HRESULT ShimShutdown() {
    LONG n = --g_startupCount;
    if (n < 0) { g_startupCount = 0; return MF_E_SHUTDOWN; }
    if (n == 0) avformat_network_deinit();
    return S_OK;
}

std::string WideToUtf8(const wchar_t* wide) {
    if (!wide || !*wide) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string out((size_t)n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const char* utf8) {
    if (!utf8 || !*utf8) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring out((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), n);
    return out;
}

int64_t RescaleTo100ns(int64_t value, AVRational timeBase) {
    if (value == AV_NOPTS_VALUE) return 0;
    return av_rescale_q(value, timeBase, AVRational{1, 10000000});
}
int64_t RescaleFrom100ns(int64_t value100ns, AVRational timeBase) {
    return av_rescale_q(value100ns, AVRational{1, 10000000}, timeBase);
}

// ============================================================================
// AttrStore
// ============================================================================
AttrStore::Value& AttrStore::Value::operator=(const Value& o) {
    if (this == &o) return *this;
    if (unk) { unk->Release(); unk = nullptr; }
    type = o.type; u32 = o.u32; u64 = o.u64; dbl = o.dbl; guid = o.guid;
    str = o.str; blob = o.blob; unk = o.unk;
    if (unk) unk->AddRef();
    return *this;
}

namespace {
HRESULT ValueToPropVariant(const AttrStore::Value& v, PROPVARIANT* pValue) {
    PropVariantInit(pValue);
    switch (v.type) {
    case MF_ATTRIBUTE_UINT32:
        pValue->vt = VT_UI4; pValue->ulVal = v.u32; return S_OK;
    case MF_ATTRIBUTE_UINT64:
        pValue->vt = VT_UI8; pValue->uhVal.QuadPart = v.u64; return S_OK;
    case MF_ATTRIBUTE_DOUBLE:
        pValue->vt = VT_R8; pValue->dblVal = v.dbl; return S_OK;
    case MF_ATTRIBUTE_GUID: {
        GUID* g = (GUID*)CoTaskMemAlloc(sizeof(GUID));
        if (!g) return E_OUTOFMEMORY;
        *g = v.guid;
        pValue->vt = VT_CLSID; pValue->puuid = g; return S_OK;
    }
    case MF_ATTRIBUTE_STRING:
        pValue->vt = VT_LPWSTR;
        pValue->pwszVal = (LPWSTR)CoTaskMemAlloc((v.str.size() + 1) * sizeof(wchar_t));
        if (!pValue->pwszVal) return E_OUTOFMEMORY;
        memcpy(pValue->pwszVal, v.str.c_str(), (v.str.size() + 1) * sizeof(wchar_t));
        return S_OK;
    case MF_ATTRIBUTE_BLOB: {
        pValue->vt = VT_VECTOR | VT_UI1;
        pValue->caub.cElems = (ULONG)v.blob.size();
        pValue->caub.pElems = (BYTE*)CoTaskMemAlloc(v.blob.empty() ? 1 : v.blob.size());
        if (!pValue->caub.pElems) return E_OUTOFMEMORY;
        if (!v.blob.empty()) memcpy(pValue->caub.pElems, v.blob.data(), v.blob.size());
        return S_OK;
    }
    case MF_ATTRIBUTE_IUNKNOWN:
        pValue->vt = VT_UNKNOWN; pValue->punkVal = v.unk;
        if (pValue->punkVal) pValue->punkVal->AddRef();
        return S_OK;
    }
    return E_INVALIDARG;
}

bool ValueFromPropVariant(REFPROPVARIANT pv, AttrStore::Value& v) {
    switch (pv.vt) {
    case VT_UI4: case VT_I4: case VT_UINT: case VT_INT:
        v.type = MF_ATTRIBUTE_UINT32; v.u32 = pv.ulVal; return true;
    case VT_UI8: case VT_I8:
        v.type = MF_ATTRIBUTE_UINT64; v.u64 = pv.uhVal.QuadPart; return true;
    case VT_R8:
        v.type = MF_ATTRIBUTE_DOUBLE; v.dbl = pv.dblVal; return true;
    case VT_CLSID:
        if (!pv.puuid) return false;
        v.type = MF_ATTRIBUTE_GUID; v.guid = *pv.puuid; return true;
    case VT_LPWSTR:
        v.type = MF_ATTRIBUTE_STRING; v.str = pv.pwszVal ? pv.pwszVal : L""; return true;
    case VT_VECTOR | VT_UI1:
        v.type = MF_ATTRIBUTE_BLOB;
        v.blob.assign(pv.caub.pElems, pv.caub.pElems + pv.caub.cElems);
        return true;
    case VT_UNKNOWN: case VT_DISPATCH:
        v.type = MF_ATTRIBUTE_IUNKNOWN; v.unk = pv.punkVal;
        if (v.unk) v.unk->AddRef();
        return true;
    default:
        return false;
    }
}

bool ValuesEqual(const AttrStore::Value& a, const AttrStore::Value& b) {
    if (a.type != b.type) return false;
    switch (a.type) {
    case MF_ATTRIBUTE_UINT32: return a.u32 == b.u32;
    case MF_ATTRIBUTE_UINT64: return a.u64 == b.u64;
    case MF_ATTRIBUTE_DOUBLE: return a.dbl == b.dbl;
    case MF_ATTRIBUTE_GUID:   return IsEqualGUID(a.guid, b.guid) != FALSE;
    case MF_ATTRIBUTE_STRING: return a.str == b.str;
    case MF_ATTRIBUTE_BLOB:   return a.blob == b.blob;
    case MF_ATTRIBUTE_IUNKNOWN: return a.unk == b.unk;
    }
    return false;
}
} // namespace

HRESULT AttrStore::GetItem(REFGUID key, PROPVARIANT* pValue) {
    if (!pValue) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    return ValueToPropVariant(it->second, pValue);
}
HRESULT AttrStore::GetItemType(REFGUID key, MF_ATTRIBUTE_TYPE* pType) {
    if (!pType) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    *pType = it->second.type;
    return S_OK;
}
HRESULT AttrStore::CompareItem(REFGUID key, REFPROPVARIANT value, BOOL* pbResult) {
    if (!pbResult) return E_POINTER;
    *pbResult = FALSE;
    Value other;
    if (!ValueFromPropVariant(value, other)) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return S_OK; // not found: result FALSE, still S_OK
    *pbResult = ValuesEqual(it->second, other) ? TRUE : FALSE;
    return S_OK;
}
HRESULT AttrStore::Compare(IMFAttributes* pTheirs, MF_ATTRIBUTES_MATCH_TYPE matchType, BOOL* pbResult) {
    if (!pTheirs || !pbResult) return E_POINTER;
    *pbResult = FALSE;
    UINT32 theirCount = 0;
    if (FAILED(pTheirs->GetCount(&theirCount))) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock_(lock);
    if (matchType == MF_ATTRIBUTES_MATCH_ALL_ITEMS && theirCount != items.size())
        return S_OK;
    if (matchType == MF_ATTRIBUTES_MATCH_THEIR_ITEMS) {
        for (UINT32 i = 0; i < theirCount; i++) {
            GUID key; PROPVARIANT pv; PropVariantInit(&pv);
            if (FAILED(pTheirs->GetItemByIndex(i, &key, &pv))) return E_INVALIDARG;
            Value other; bool ok = ValueFromPropVariant(pv, other);
            PropVariantClear(&pv);
            auto it = items.find(key);
            if (!ok || it == items.end() || !ValuesEqual(it->second, other))
                return S_OK;
        }
        *pbResult = TRUE;
        return S_OK;
    }
    // OUR_ITEMS / ALL_ITEMS / INTERSECTION: every item of ours that exists
    // in theirs must match; OUR/ALL additionally require presence.
    bool anyIntersection = false;
    for (const auto& kv : items) {
        PROPVARIANT pv; PropVariantInit(&pv);
        HRESULT hr = pTheirs->GetItem(kv.first, &pv);
        if (FAILED(hr)) {
            if (matchType == MF_ATTRIBUTES_MATCH_INTERSECTION) continue;
            return S_OK;
        }
        Value other; bool ok = ValueFromPropVariant(pv, other);
        PropVariantClear(&pv);
        if (!ok || !ValuesEqual(kv.second, other)) return S_OK;
        anyIntersection = true;
    }
    *pbResult = (matchType == MF_ATTRIBUTES_MATCH_INTERSECTION)
                    ? (anyIntersection ? TRUE : FALSE) : TRUE;
    return S_OK;
}
HRESULT AttrStore::GetUINT32(REFGUID key, UINT32* pValue) {
    if (!pValue) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_UINT32) return MF_E_INVALIDTYPE;
    *pValue = it->second.u32;
    return S_OK;
}
HRESULT AttrStore::GetUINT64(REFGUID key, UINT64* pValue) {
    if (!pValue) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type == MF_ATTRIBUTE_UINT64) { *pValue = it->second.u64; return S_OK; }
    if (it->second.type == MF_ATTRIBUTE_UINT32) { *pValue = it->second.u32; return S_OK; }
    return MF_E_INVALIDTYPE;
}
HRESULT AttrStore::GetDouble(REFGUID key, double* pValue) {
    if (!pValue) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_DOUBLE) return MF_E_INVALIDTYPE;
    *pValue = it->second.dbl;
    return S_OK;
}
HRESULT AttrStore::GetGUID(REFGUID key, GUID* pValue) {
    if (!pValue) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_GUID) return MF_E_INVALIDTYPE;
    *pValue = it->second.guid;
    return S_OK;
}
HRESULT AttrStore::GetStringLength(REFGUID key, UINT32* pcchLength) {
    if (!pcchLength) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_STRING) return MF_E_INVALIDTYPE;
    *pcchLength = (UINT32)it->second.str.size();
    return S_OK;
}
HRESULT AttrStore::GetString(REFGUID key, LPWSTR pwszValue, UINT32 cchBufSize, UINT32* pcchLength) {
    if (!pwszValue) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_STRING) return MF_E_INVALIDTYPE;
    const std::wstring& s = it->second.str;
    if (pcchLength) *pcchLength = (UINT32)s.size();
    if (cchBufSize < s.size() + 1) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    memcpy(pwszValue, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    return S_OK;
}
HRESULT AttrStore::GetAllocatedString(REFGUID key, LPWSTR* ppwszValue, UINT32* pcchLength) {
    if (!ppwszValue) return E_POINTER;
    *ppwszValue = nullptr;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_STRING) return MF_E_INVALIDTYPE;
    const std::wstring& s = it->second.str;
    LPWSTR buf = (LPWSTR)CoTaskMemAlloc((s.size() + 1) * sizeof(wchar_t));
    if (!buf) return E_OUTOFMEMORY;
    memcpy(buf, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    *ppwszValue = buf;
    if (pcchLength) *pcchLength = (UINT32)s.size();
    return S_OK;
}
HRESULT AttrStore::GetBlobSize(REFGUID key, UINT32* pcbBlobSize) {
    if (!pcbBlobSize) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_BLOB) return MF_E_INVALIDTYPE;
    *pcbBlobSize = (UINT32)it->second.blob.size();
    return S_OK;
}
HRESULT AttrStore::GetBlob(REFGUID key, UINT8* pBuf, UINT32 cbBufSize, UINT32* pcbBlobSize) {
    if (!pBuf && cbBufSize) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_BLOB) return MF_E_INVALIDTYPE;
    if (pcbBlobSize) *pcbBlobSize = (UINT32)it->second.blob.size();
    if (cbBufSize < it->second.blob.size())
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    if (!it->second.blob.empty())
        memcpy(pBuf, it->second.blob.data(), it->second.blob.size());
    return S_OK;
}
HRESULT AttrStore::GetAllocatedBlob(REFGUID key, UINT8** ppBuf, UINT32* pcbSize) {
    if (!ppBuf) return E_POINTER;
    *ppBuf = nullptr;
    std::lock_guard<std::mutex> lock_(lock);
    auto it = items.find(key);
    if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
    if (it->second.type != MF_ATTRIBUTE_BLOB) return MF_E_INVALIDTYPE;
    UINT8* buf = (UINT8*)CoTaskMemAlloc(it->second.blob.empty() ? 1 : it->second.blob.size());
    if (!buf) return E_OUTOFMEMORY;
    if (!it->second.blob.empty()) memcpy(buf, it->second.blob.data(), it->second.blob.size());
    *ppBuf = buf;
    if (pcbSize) *pcbSize = (UINT32)it->second.blob.size();
    return S_OK;
}
HRESULT AttrStore::GetUnknown(REFGUID key, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    IUnknown* unk = nullptr;
    {
        std::lock_guard<std::mutex> lock_(lock);
        auto it = items.find(key);
        if (it == items.end()) return MF_E_ATTRIBUTENOTFOUND;
        if (it->second.type != MF_ATTRIBUTE_IUNKNOWN) return MF_E_INVALIDTYPE;
        unk = it->second.unk;
        if (unk) unk->AddRef();
    }
    if (!unk) return MF_E_ATTRIBUTENOTFOUND;
    HRESULT hr = unk->QueryInterface(riid, ppv);
    unk->Release();
    return hr;
}
HRESULT AttrStore::SetItem(REFGUID key, REFPROPVARIANT value) {
    Value v;
    if (!ValueFromPropVariant(value, v)) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items[key] = v;
    return S_OK;
}
HRESULT AttrStore::DeleteItem(REFGUID key) {
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items.erase(key);
    return S_OK;
}
HRESULT AttrStore::DeleteAllItems() {
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items.clear();
    return S_OK;
}
HRESULT AttrStore::SetUINT32(REFGUID key, UINT32 value) {
    Value v; v.type = MF_ATTRIBUTE_UINT32; v.u32 = value;
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items[key] = v; return S_OK;
}
HRESULT AttrStore::SetUINT64(REFGUID key, UINT64 value) {
    Value v; v.type = MF_ATTRIBUTE_UINT64; v.u64 = value;
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items[key] = v; return S_OK;
}
HRESULT AttrStore::SetDouble(REFGUID key, double value) {
    Value v; v.type = MF_ATTRIBUTE_DOUBLE; v.dbl = value;
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items[key] = v; return S_OK;
}
HRESULT AttrStore::SetGUID(REFGUID key, REFGUID value) {
    Value v; v.type = MF_ATTRIBUTE_GUID; v.guid = value;
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items[key] = v; return S_OK;
}
HRESULT AttrStore::SetString(REFGUID key, LPCWSTR value) {
    if (!value) return E_POINTER;
    Value v; v.type = MF_ATTRIBUTE_STRING; v.str = value;
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items[key] = v; return S_OK;
}
HRESULT AttrStore::SetBlob(REFGUID key, const UINT8* pBuf, UINT32 cbBufSize) {
    if (!pBuf && cbBufSize) return E_POINTER;
    Value v; v.type = MF_ATTRIBUTE_BLOB;
    if (cbBufSize) v.blob.assign(pBuf, pBuf + cbBufSize);
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items[key] = v; return S_OK;
}
HRESULT AttrStore::SetUnknown(REFGUID key, IUnknown* pUnknown) {
    Value v; v.type = MF_ATTRIBUTE_IUNKNOWN; v.unk = pUnknown;
    if (v.unk) v.unk->AddRef();
    std::lock_guard<std::mutex> lock_(lock);
    if (storeLocked) return MF_E_INVALIDREQUEST;
    items[key] = v; return S_OK;
}
HRESULT AttrStore::LockStore() {
    std::lock_guard<std::mutex> lock_(lock);
    storeLocked = true; return S_OK;
}
HRESULT AttrStore::UnlockStore() {
    std::lock_guard<std::mutex> lock_(lock);
    storeLocked = false; return S_OK;
}
HRESULT AttrStore::GetCount(UINT32* pcItems) {
    if (!pcItems) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    *pcItems = (UINT32)items.size();
    return S_OK;
}
HRESULT AttrStore::GetItemByIndex(UINT32 index, GUID* pguidKey, PROPVARIANT* pValue) {
    if (!pguidKey || !pValue) return E_POINTER;
    std::lock_guard<std::mutex> lock_(lock);
    if (index >= items.size()) return E_INVALIDARG;
    auto it = items.begin();
    std::advance(it, index);
    *pguidKey = it->first;
    return ValueToPropVariant(it->second, pValue);
}
HRESULT AttrStore::CopyAllItems(IMFAttributes* pDest) {
    if (!pDest) return E_POINTER;
    std::vector<std::pair<GUID, Value>> snapshot;
    {
        std::lock_guard<std::mutex> lock_(lock);
        for (const auto& kv : items) snapshot.push_back(kv);
    }
    for (const auto& kv : snapshot) {
        PROPVARIANT pv;
        HRESULT hr = ValueToPropVariant(kv.second, &pv);
        if (FAILED(hr)) return hr;
        hr = pDest->SetItem(kv.first, pv);
        PropVariantClear(&pv);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}
bool AttrStore::Has(REFGUID key) {
    std::lock_guard<std::mutex> lock_(lock);
    return items.find(key) != items.end();
}
bool AttrStore::TryGetGUID(REFGUID key, GUID& out) {
    return SUCCEEDED(GetGUID(key, &out));
}
bool AttrStore::TryGetUINT32(REFGUID key, UINT32& out) {
    return SUCCEEDED(GetUINT32(key, &out));
}
bool AttrStore::TryGetUINT64(REFGUID key, UINT64& out) {
    return SUCCEEDED(GetUINT64(key, &out));
}
void AttrStore::CloneInto(AttrStore& dest) {
    std::lock_guard<std::mutex> lock_(lock);
    std::lock_guard<std::mutex> dlock(dest.lock);
    dest.items = items;
}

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

// IUnknown implementation for a single-interface class (plus IUnknown).
#define SHIM_IUNKNOWN_IMPL(Class, Iface) \
    HRESULT STDMETHODCALLTYPE Class::QueryInterface(REFIID riid, void** ppv) { \
        if (!ppv) return E_POINTER; \
        *ppv = nullptr; \
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_##Iface)) { \
            *ppv = static_cast<Iface*>(this); AddRef(); return S_OK; \
        } \
        return E_NOINTERFACE; \
    } \
    ULONG STDMETHODCALLTYPE Class::AddRef() { return RefCounted::AddRef(); } \
    ULONG STDMETHODCALLTYPE Class::Release() { \
        ULONG n = (ULONG)(ref - 1); \
        if (ReleaseRef()) delete this; \
        return n; \
    }

// ============================================================================
// CAttributes / CMediaType
// ============================================================================
SHIM_IUNKNOWN_IMPL(CAttributes, IMFAttributes)
SHIM_ATTRIBUTES_IMPL(CAttributes)

HRESULT STDMETHODCALLTYPE CMediaType::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFMediaType)) {
        *ppv = static_cast<IMFMediaType*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CMediaType::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CMediaType::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CMediaType)

HRESULT STDMETHODCALLTYPE CMediaType::GetMajorType(GUID* pguidMajorType) {
    if (!pguidMajorType) return E_POINTER;
    return m_attrs.GetGUID(MF_MT_MAJOR_TYPE, pguidMajorType);
}
HRESULT STDMETHODCALLTYPE CMediaType::IsCompressedFormat(BOOL* pfCompressed) {
    if (!pfCompressed) return E_POINTER;
    UINT32 v = 0;
    if (SUCCEEDED(m_attrs.GetUINT32(MF_MT_COMPRESSED, &v))) {
        *pfCompressed = v ? TRUE : FALSE;
        return S_OK;
    }
    GUID subtype = GUID_NULL;
    if (SUCCEEDED(m_attrs.GetGUID(MF_MT_SUBTYPE, &subtype)))
        *pfCompressed = IsRawSubtype(subtype) ? FALSE : TRUE;
    else
        *pfCompressed = FALSE;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaType::IsEqual(IMFMediaType* pIMediaType, DWORD* pdwFlags) {
    if (!pIMediaType) return E_POINTER;
    if (pdwFlags) *pdwFlags = 0;
    GUID majorA = GUID_NULL, majorB = GUID_NULL, subA = GUID_NULL, subB = GUID_NULL;
    m_attrs.GetGUID(MF_MT_MAJOR_TYPE, &majorA);
    m_attrs.GetGUID(MF_MT_SUBTYPE, &subA);
    pIMediaType->GetGUID(MF_MT_MAJOR_TYPE, &majorB);
    pIMediaType->GetGUID(MF_MT_SUBTYPE, &subB);
    DWORD flags = 0;
    if (IsEqualGUID(majorA, majorB)) flags |= MF_MEDIATYPE_EQUAL_MAJOR_TYPES;
    if (IsEqualGUID(subA, subB)) flags |= MF_MEDIATYPE_EQUAL_FORMAT_TYPES;
    // Format data: compare the well-known format attributes when present.
    static const GUID* kFormatKeys[] = {
        &MF_MT_FRAME_SIZE, &MF_MT_FRAME_RATE, &MF_MT_AUDIO_NUM_CHANNELS,
        &MF_MT_AUDIO_SAMPLES_PER_SECOND, &MF_MT_AUDIO_BITS_PER_SAMPLE,
        &MF_MT_INTERLACE_MODE, &MF_MT_PIXEL_ASPECT_RATIO,
    };
    bool formatEqual = (flags & MF_MEDIATYPE_EQUAL_FORMAT_TYPES) != 0;
    for (const GUID* key : kFormatKeys) {
        PROPVARIANT a, b; PropVariantInit(&a); PropVariantInit(&b);
        HRESULT ha = m_attrs.GetItem(*key, &a);
        HRESULT hb = pIMediaType->GetItem(*key, &b);
        if (SUCCEEDED(ha) && SUCCEEDED(hb)) {
            BOOL same = FALSE;
            // Compare via a temporary store is overkill; compare variants.
            if (a.vt != b.vt) same = FALSE;
            else if (a.vt == VT_UI4) same = a.ulVal == b.ulVal;
            else if (a.vt == VT_UI8) same = a.uhVal.QuadPart == b.uhVal.QuadPart;
            else same = TRUE;
            if (!same) formatEqual = false;
        } else if (SUCCEEDED(ha) != SUCCEEDED(hb)) {
            formatEqual = false;
        }
        PropVariantClear(&a); PropVariantClear(&b);
    }
    if (formatEqual) flags |= MF_MEDIATYPE_EQUAL_FORMAT_DATA;
    if (pdwFlags) *pdwFlags = flags;
    return (flags & (MF_MEDIATYPE_EQUAL_MAJOR_TYPES |
                     MF_MEDIATYPE_EQUAL_FORMAT_TYPES |
                     MF_MEDIATYPE_EQUAL_FORMAT_DATA)) ==
                   (MF_MEDIATYPE_EQUAL_MAJOR_TYPES |
                    MF_MEDIATYPE_EQUAL_FORMAT_TYPES |
                    MF_MEDIATYPE_EQUAL_FORMAT_DATA)
               ? S_OK : S_FALSE;
}
HRESULT STDMETHODCALLTYPE CMediaType::GetRepresentation(GUID, void** ppvRepresentation) {
    if (ppvRepresentation) *ppvRepresentation = nullptr;
    return E_NOTIMPL; // no AM_MEDIA_TYPE / WAVEFORMATEX representation in shim
}
HRESULT STDMETHODCALLTYPE CMediaType::FreeRepresentation(GUID, void*) {
    return E_NOTIMPL;
}
HRESULT CMediaType::Clone(IMFMediaType** ppType) {
    if (!ppType) return E_POINTER;
    ComPtr<CMediaType> clone(new CMediaType());
    m_attrs.CloneInto(clone->m_attrs);
    *ppType = clone.Detach();
    return S_OK;
}

HRESULT CloneMediaType(IMFMediaType* type, IMFMediaType** ppClone) {
    if (!type || !ppClone) return E_POINTER;
    *ppClone = nullptr;
    ComPtr<CMediaType> clone(new CMediaType());
    HRESULT hr = type->CopyAllItems(clone.Get());
    if (FAILED(hr)) return hr;
    *ppClone = clone.Detach();
    return S_OK;
}

// ============================================================================
// CBuffer
// ============================================================================
CBuffer::CBuffer(DWORD cbMaxLength) : m_data(cbMaxLength) {}
CBuffer::CBuffer(DWORD width, DWORD height, DWORD fourcc, BOOL bottomUp,
                 DWORD cbTotal, LONG pitch)
    : m_data(cbTotal), m_width(width), m_height(height), m_fourcc(fourcc),
      m_pitch(pitch), m_bottomUp(bottomUp != FALSE) {
    m_currentLength = cbTotal;
}

HRESULT STDMETHODCALLTYPE CBuffer::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFMediaBuffer)) {
        *ppv = static_cast<IMFMediaBuffer*>(this); AddRef(); return S_OK;
    }
    if (Is2D() && IsEqualGUID(riid, IID_IMF2DBuffer)) {
        *ppv = static_cast<IMF2DBuffer*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CBuffer::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CBuffer::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
HRESULT STDMETHODCALLTYPE CBuffer::Lock(BYTE** ppbBuffer, DWORD* pcbMaxLength, DWORD* pcbCurrentLength) {
    if (!ppbBuffer) return E_POINTER;
    *ppbBuffer = m_data.empty() ? nullptr : m_data.data();
    if (pcbMaxLength) *pcbMaxLength = (DWORD)m_data.size();
    if (pcbCurrentLength) *pcbCurrentLength = m_currentLength;
    m_locked = true;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CBuffer::Unlock() { m_locked = false; return S_OK; }
HRESULT STDMETHODCALLTYPE CBuffer::GetCurrentLength(DWORD* pcbCurrentLength) {
    if (!pcbCurrentLength) return E_POINTER;
    *pcbCurrentLength = m_currentLength;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CBuffer::SetCurrentLength(DWORD cbCurrentLength) {
    if (cbCurrentLength > m_data.size()) return E_INVALIDARG;
    m_currentLength = cbCurrentLength;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CBuffer::GetMaxLength(DWORD* pcbMaxLength) {
    if (!pcbMaxLength) return E_POINTER;
    *pcbMaxLength = (DWORD)m_data.size();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CBuffer::Lock2D(BYTE** ppbScanline0, LONG* plPitch) {
    if (!Is2D()) return E_NOTIMPL;
    return GetScanline0AndPitch(ppbScanline0, plPitch);
}
HRESULT STDMETHODCALLTYPE CBuffer::Unlock2D() { return S_OK; }
HRESULT STDMETHODCALLTYPE CBuffer::GetScanline0AndPitch(BYTE** pbScanline0, LONG* plPitch) {
    if (!pbScanline0 || !plPitch) return E_POINTER;
    if (!Is2D()) return E_NOTIMPL;
    // Bottom-up formats: scanline 0 is the last row in memory, pitch negative.
    if (m_bottomUp && m_height > 0) {
        *pbScanline0 = m_data.data() + (size_t)(m_height - 1) * (size_t)labs(m_pitch);
        *plPitch = -labs(m_pitch);
    } else {
        *pbScanline0 = m_data.empty() ? nullptr : m_data.data();
        *plPitch = m_pitch;
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CBuffer::IsContiguousFormat(BOOL* pfIsContiguous) {
    if (!pfIsContiguous) return E_POINTER;
    *pfIsContiguous = TRUE; // shim buffers are always one contiguous block
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CBuffer::GetContiguousLength(DWORD* pcbLength) {
    if (!pcbLength) return E_POINTER;
    *pcbLength = (DWORD)m_data.size();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CBuffer::ContiguousCopyTo(BYTE* pbDestBuffer, DWORD cbDestBuffer) {
    if (!pbDestBuffer) return E_POINTER;
    if (cbDestBuffer < m_data.size()) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    if (!m_data.empty()) memcpy(pbDestBuffer, m_data.data(), m_data.size());
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CBuffer::ContiguousCopyFrom(const BYTE* pbSrcBuffer, DWORD cbSrcBuffer) {
    if (!pbSrcBuffer) return E_POINTER;
    if (cbSrcBuffer > m_data.size()) return E_INVALIDARG;
    memcpy(m_data.data(), pbSrcBuffer, cbSrcBuffer);
    m_currentLength = (DWORD)m_data.size();
    return S_OK;
}

// ============================================================================
// CSample
// ============================================================================
HRESULT STDMETHODCALLTYPE CSample::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFSample)) {
        *ppv = static_cast<IMFSample*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CSample::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CSample::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CSample)

HRESULT STDMETHODCALLTYPE CSample::GetSampleFlags(DWORD* pdwSampleFlags) {
    if (!pdwSampleFlags) return E_POINTER;
    *pdwSampleFlags = m_flags;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::SetSampleFlags(DWORD dwSampleFlags) {
    m_flags = dwSampleFlags; return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::GetSampleTime(LONGLONG* phnsSampleTime) {
    if (!phnsSampleTime) return E_POINTER;
    if (!m_hasTime) return MF_E_NO_SAMPLE_TIMESTAMP;
    *phnsSampleTime = m_time;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::SetSampleTime(LONGLONG hnsSampleTime) {
    m_time = hnsSampleTime; m_hasTime = true; return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::GetSampleDuration(LONGLONG* phnsSampleDuration) {
    if (!phnsSampleDuration) return E_POINTER;
    *phnsSampleDuration = m_duration;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::SetSampleDuration(LONGLONG hnsSampleDuration) {
    m_duration = hnsSampleDuration; return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::GetBufferCount(DWORD* pdwBufferCount) {
    if (!pdwBufferCount) return E_POINTER;
    *pdwBufferCount = (DWORD)m_buffers.size();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::GetBufferByIndex(DWORD dwIndex, IMFMediaBuffer** ppBuffer) {
    if (!ppBuffer) return E_POINTER;
    *ppBuffer = nullptr;
    if (dwIndex >= m_buffers.size()) return E_INVALIDARG;
    *ppBuffer = m_buffers[dwIndex].Get();
    (*ppBuffer)->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::ConvertToContiguousBuffer(IMFMediaBuffer** ppBuffer) {
    if (!ppBuffer) return E_POINTER;
    *ppBuffer = nullptr;
    if (m_buffers.size() == 1) {
        *ppBuffer = m_buffers[0].Get();
        (*ppBuffer)->AddRef();
        return S_OK;
    }
    DWORD total = 0;
    GetTotalLength(&total);
    ComPtr<CBuffer> joined(new CBuffer(total));
    BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
    joined->Lock(&dest, &maxLen, &curLen);
    DWORD offset = 0;
    for (auto& buf : m_buffers) {
        BYTE* src = nullptr; DWORD srcMax = 0, srcCur = 0;
        if (SUCCEEDED(buf->Lock(&src, &srcMax, &srcCur)) && srcCur) {
            memcpy(dest + offset, src, srcCur);
            offset += srcCur;
        }
        buf->Unlock();
    }
    joined->Unlock();
    joined->SetCurrentLength(offset);
    m_buffers.clear();
    m_buffers.push_back(ComPtr<IMFMediaBuffer>(joined.Get()));
    joined->AddRef();
    *ppBuffer = joined.Detach();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::AddBuffer(IMFMediaBuffer* pBuffer) {
    if (!pBuffer) return E_POINTER;
    pBuffer->AddRef();
    m_buffers.push_back(ComPtr<IMFMediaBuffer>(pBuffer));
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::RemoveBufferByIndex(DWORD dwIndex) {
    if (dwIndex >= m_buffers.size()) return E_INVALIDARG;
    m_buffers.erase(m_buffers.begin() + dwIndex);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::RemoveAllBuffers() {
    m_buffers.clear(); return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::GetTotalLength(DWORD* pcbTotalLength) {
    if (!pcbTotalLength) return E_POINTER;
    DWORD total = 0;
    for (auto& buf : m_buffers) {
        DWORD len = 0;
        if (SUCCEEDED(buf->GetCurrentLength(&len))) total += len;
    }
    *pcbTotalLength = total;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSample::CopyToBuffer(IMFMediaBuffer* pBuffer) {
    if (!pBuffer) return E_POINTER;
    DWORD total = 0;
    GetTotalLength(&total);
    DWORD maxLen = 0;
    pBuffer->GetMaxLength(&maxLen);
    if (maxLen < total) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    BYTE* dest = nullptr; DWORD cur = 0;
    HRESULT hr = pBuffer->Lock(&dest, &maxLen, &cur);
    if (FAILED(hr)) return hr;
    DWORD offset = 0;
    for (auto& buf : m_buffers) {
        BYTE* src = nullptr; DWORD srcMax = 0, srcCur = 0;
        if (SUCCEEDED(buf->Lock(&src, &srcMax, &srcCur)) && srcCur) {
            memcpy(dest + offset, src, srcCur);
            offset += srcCur;
        }
        buf->Unlock();
    }
    pBuffer->Unlock();
    return pBuffer->SetCurrentLength(offset);
}

// ============================================================================
// CByteStream
// ============================================================================
CByteStream::CByteStream(HANDLE file, bool readable, bool writable)
    : m_file(file), m_readable(readable), m_writable(writable) {}
CByteStream::CByteStream(IStream* stream) : m_stream(stream) {
    if (m_stream) m_stream->AddRef();
    STATSTG st{};
    if (m_stream && SUCCEEDED(m_stream->Stat(&st, STATFLAG_NONAME))) {
        m_readable = true;
        m_writable = true; // IStream gives no reliable read-only signal here
        m_seekable = true;
    }
}
CByteStream::~CByteStream() {
    if (m_file != INVALID_HANDLE_VALUE) CloseHandle(m_file);
}
SHIM_IUNKNOWN_IMPL(CByteStream, IMFByteStream)

HRESULT STDMETHODCALLTYPE CByteStream::GetCapabilities(DWORD* pdwCapabilities) {
    if (!pdwCapabilities) return E_POINTER;
    DWORD caps = MFBYTESTREAM_DOES_NOT_USE_NETWORK;
    if (m_readable) caps |= MFBYTESTREAM_IS_READABLE;
    if (m_writable) caps |= MFBYTESTREAM_IS_WRITABLE;
    if (m_seekable) caps |= MFBYTESTREAM_IS_SEEKABLE;
    *pdwCapabilities = caps;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CByteStream::GetLength(QWORD* pqwLength) {
    if (!pqwLength) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_closed) return MF_E_INVALIDREQUEST;
    if (m_file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(m_file, &size)) return HRESULT_FROM_WIN32(GetLastError());
        *pqwLength = (QWORD)size.QuadPart;
        return S_OK;
    }
    if (m_stream) {
        STATSTG st{};
        HRESULT hr = m_stream->Stat(&st, STATFLAG_NONAME);
        if (FAILED(hr)) return hr;
        *pqwLength = st.cbSize.QuadPart;
        return S_OK;
    }
    return MF_E_INVALIDREQUEST;
}
HRESULT STDMETHODCALLTYPE CByteStream::SetLength(QWORD qwLength) {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_closed || !m_writable) return MF_E_INVALIDREQUEST;
    if (m_file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER pos{}; pos.QuadPart = (LONGLONG)qwLength;
        if (!SetFilePointerEx(m_file, pos, nullptr, FILE_BEGIN))
            return HRESULT_FROM_WIN32(GetLastError());
        if (!SetEndOfFile(m_file)) return HRESULT_FROM_WIN32(GetLastError());
        return S_OK;
    }
    if (m_stream) {
        ULARGE_INTEGER size{}; size.QuadPart = qwLength;
        return m_stream->SetSize(size);
    }
    return MF_E_INVALIDREQUEST;
}
HRESULT STDMETHODCALLTYPE CByteStream::GetCurrentPosition(QWORD* pqwPosition) {
    if (!pqwPosition) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER zero{}, pos{};
        if (!SetFilePointerEx(m_file, zero, &pos, FILE_CURRENT))
            return HRESULT_FROM_WIN32(GetLastError());
        *pqwPosition = (QWORD)pos.QuadPart;
        return S_OK;
    }
    if (m_stream) {
        LARGE_INTEGER zero{}; ULARGE_INTEGER pos{};
        HRESULT hr = m_stream->Seek(zero, STREAM_SEEK_CUR, &pos);
        if (FAILED(hr)) return hr;
        *pqwPosition = pos.QuadPart;
        return S_OK;
    }
    return MF_E_INVALIDREQUEST;
}
HRESULT STDMETHODCALLTYPE CByteStream::SetCurrentPosition(QWORD qwPosition) {
    return Seek(msoBegin, (LONGLONG)qwPosition, 0, nullptr);
}
HRESULT STDMETHODCALLTYPE CByteStream::IsEndOfStream(BOOL* pfEndOfStream) {
    if (!pfEndOfStream) return E_POINTER;
    QWORD pos = 0, len = 0;
    if (FAILED(GetCurrentPosition(&pos)) || FAILED(GetLength(&len))) {
        *pfEndOfStream = FALSE;
        return S_OK;
    }
    *pfEndOfStream = pos >= len ? TRUE : FALSE;
    return S_OK;
}
HRESULT CByteStream::ReadLocked(BYTE* pb, ULONG cb, ULONG* pcbRead) {
    if (pcbRead) *pcbRead = 0;
    if (m_closed) return MF_E_INVALIDREQUEST;
    if (!m_readable) return MF_E_INVALIDREQUEST;
    if (m_file != INVALID_HANDLE_VALUE) {
        DWORD read = 0;
        if (!ReadFile(m_file, pb, cb, &read, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());
        if (pcbRead) *pcbRead = read;
        return S_OK;
    }
    if (m_stream) {
        ULONG read = 0;
        HRESULT hr = m_stream->Read(pb, cb, &read);
        if (pcbRead) *pcbRead = read;
        return hr == S_FALSE ? S_OK : hr;
    }
    return MF_E_INVALIDREQUEST;
}
HRESULT CByteStream::WriteLocked(const BYTE* pb, ULONG cb, ULONG* pcbWritten) {
    if (pcbWritten) *pcbWritten = 0;
    if (m_closed || !m_writable) return MF_E_INVALIDREQUEST;
    if (m_file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        if (!WriteFile(m_file, pb, cb, &written, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());
        if (pcbWritten) *pcbWritten = written;
        return S_OK;
    }
    if (m_stream) {
        ULONG written = 0;
        HRESULT hr = m_stream->Write(pb, cb, &written);
        if (pcbWritten) *pcbWritten = written;
        return hr;
    }
    return MF_E_INVALIDREQUEST;
}
HRESULT STDMETHODCALLTYPE CByteStream::Read(BYTE* pb, ULONG cb, ULONG* pcbRead) {
    if (!pb && cb) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    return ReadLocked(pb, cb, pcbRead);
}
HRESULT STDMETHODCALLTYPE CByteStream::Write(const BYTE* pb, ULONG cb, ULONG* pcbWritten) {
    if (!pb && cb) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    return WriteLocked(pb, cb, pcbWritten);
}
HRESULT STDMETHODCALLTYPE CByteStream::BeginRead(BYTE* pb, ULONG cb, IMFAsyncCallback* pCallback, IUnknown* punkState) {
    if (!pCallback) return E_POINTER;
    ComPtr<CAsyncResult> result(new CAsyncResult(this, pCallback, punkState));
    ULONG read = 0;
    HRESULT hr = Read(pb, cb, &read);
    result->bytesTransferred = read;
    result->SetStatus(hr);
    InvokeCallbackAsync(result.Get());
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CByteStream::EndRead(IMFAsyncResult* pResult, ULONG* pcbRead) {
    if (!pResult) return E_POINTER;
    if (pcbRead) {
        *pcbRead = 0;
        // Our async results carry the byte count; foreign results do not.
        ComPtr<IUnknown> obj;
        if (SUCCEEDED(pResult->GetObject(obj.ReleaseAndGetAddressOf())) &&
            obj.Get() == static_cast<IUnknown*>(static_cast<IMFByteStream*>(this))) {
            *pcbRead = static_cast<CAsyncResult*>(pResult)->bytesTransferred;
        }
    }
    return pResult->GetStatus();
}
HRESULT STDMETHODCALLTYPE CByteStream::BeginWrite(const BYTE* pb, ULONG cb, IMFAsyncCallback* pCallback, IUnknown* punkState) {
    if (!pCallback) return E_POINTER;
    ComPtr<CAsyncResult> result(new CAsyncResult(this, pCallback, punkState));
    ULONG written = 0;
    HRESULT hr = Write(pb, cb, &written);
    result->bytesTransferred = written;
    result->SetStatus(hr);
    InvokeCallbackAsync(result.Get());
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CByteStream::EndWrite(IMFAsyncResult* pResult, ULONG* pcbWritten) {
    if (!pResult) return E_POINTER;
    if (pcbWritten) {
        *pcbWritten = 0;
        ComPtr<IUnknown> obj;
        if (SUCCEEDED(pResult->GetObject(obj.ReleaseAndGetAddressOf())) &&
            obj.Get() == static_cast<IUnknown*>(static_cast<IMFByteStream*>(this))) {
            *pcbWritten = static_cast<CAsyncResult*>(pResult)->bytesTransferred;
        }
    }
    return pResult->GetStatus();
}
HRESULT STDMETHODCALLTYPE CByteStream::Seek(MFBYTESTREAM_SEEK_ORIGIN SeekOrigin, LONGLONG llSeekOffset, DWORD /*dwSeekFlags*/, QWORD* pqwCurrentPosition) {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_closed) return MF_E_INVALIDREQUEST;
    if (m_file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER offset{}; offset.QuadPart = llSeekOffset;
        LARGE_INTEGER pos{};
        DWORD method = SeekOrigin == msoCurrent ? FILE_CURRENT : FILE_BEGIN;
        if (!SetFilePointerEx(m_file, offset, &pos, method))
            return HRESULT_FROM_WIN32(GetLastError());
        if (pqwCurrentPosition) *pqwCurrentPosition = (QWORD)pos.QuadPart;
        return S_OK;
    }
    if (m_stream) {
        LARGE_INTEGER offset{}; offset.QuadPart = llSeekOffset;
        ULARGE_INTEGER pos{};
        DWORD origin = SeekOrigin == msoCurrent ? STREAM_SEEK_CUR : STREAM_SEEK_SET;
        HRESULT hr = m_stream->Seek(offset, origin, &pos);
        if (FAILED(hr)) return hr;
        if (pqwCurrentPosition) *pqwCurrentPosition = pos.QuadPart;
        return S_OK;
    }
    return MF_E_INVALIDREQUEST;
}
HRESULT STDMETHODCALLTYPE CByteStream::Flush() {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_file != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(m_file);
        return S_OK;
    }
    if (m_stream) return m_stream->Commit(STGC_DEFAULT);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CByteStream::Close() {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_file != INVALID_HANDLE_VALUE) {
        CloseHandle(m_file);
        m_file = INVALID_HANDLE_VALUE;
    }
    m_stream.Reset();
    m_closed = true;
    return S_OK;
}

// ============================================================================
// CAsyncResult / callback invocation
// ============================================================================
CAsyncResult::CAsyncResult(IUnknown* object, IMFAsyncCallback* callback, IUnknown* state)
    : m_object(object), m_callback(callback), m_state(state) {
    if (m_object) m_object->AddRef();
    if (m_callback) m_callback->AddRef();
    if (m_state) m_state->AddRef();
}
SHIM_IUNKNOWN_IMPL(CAsyncResult, IMFAsyncResult)
HRESULT STDMETHODCALLTYPE CAsyncResult::GetState(IUnknown** ppunkState) {
    if (!ppunkState) return E_POINTER;
    *ppunkState = m_state.Get();
    if (*ppunkState) (*ppunkState)->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CAsyncResult::GetStatus() { return m_status; }
HRESULT STDMETHODCALLTYPE CAsyncResult::SetStatus(HRESULT hrStatus) {
    m_status = hrStatus; return S_OK;
}
HRESULT STDMETHODCALLTYPE CAsyncResult::GetObject(IUnknown** ppObject) {
    if (!ppObject) return E_POINTER;
    *ppObject = m_object.Get();
    if (*ppObject) (*ppObject)->AddRef();
    return S_OK;
}
IUnknown* STDMETHODCALLTYPE CAsyncResult::GetStateNoAddRef() { return m_state.Get(); }

void InvokeCallbackAsync(CAsyncResult* result) {
    if (!result || !result->Callback()) return;
    ComPtr<CAsyncResult> held(result);
    held->AddRef();
    std::thread([held]() mutable {
        IMFAsyncCallback* cb = held->Callback();
        if (cb) cb->Invoke(held.Get());
    }).detach();
}

HRESULT InvokeCallback(IMFAsyncResult* result) {
    if (!result) return E_POINTER;
    // Only shim async results carry their callback; that is the only kind
    // MFInvokeCallback is documented to be used with (results created by
    // MFCreateAsyncResult).
    ComPtr<IUnknown> obj;
    result->GetObject(obj.ReleaseAndGetAddressOf());
    CAsyncResult* shimResult = static_cast<CAsyncResult*>(result);
    IMFAsyncCallback* cb = shimResult->Callback();
    if (!cb) return E_INVALIDARG;
    return cb->Invoke(result);
}

// ============================================================================
// CMediaEvent / CEventQueue
// ============================================================================
CMediaEvent::CMediaEvent(MediaEventType type, REFGUID extendedType, HRESULT status,
                         const PROPVARIANT* value)
    : m_type(type), m_extendedType(extendedType), m_status(status) {
    PropVariantInit(&m_value);
    if (value) PropVariantCopy(&m_value, value);
}
CMediaEvent::~CMediaEvent() { PropVariantClear(&m_value); }
HRESULT STDMETHODCALLTYPE CMediaEvent::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFMediaEvent)) {
        *ppv = static_cast<IMFMediaEvent*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CMediaEvent::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CMediaEvent::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CMediaEvent)
HRESULT STDMETHODCALLTYPE CMediaEvent::GetType(MediaEventType* pmet) {
    if (!pmet) return E_POINTER;
    *pmet = m_type; return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaEvent::GetExtendedType(GUID* pguidExtendedType) {
    if (!pguidExtendedType) return E_POINTER;
    *pguidExtendedType = m_extendedType; return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaEvent::GetStatus(HRESULT* phrStatus) {
    if (!phrStatus) return E_POINTER;
    *phrStatus = m_status; return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaEvent::GetValue(PROPVARIANT* pvValue) {
    if (!pvValue) return E_POINTER;
    PropVariantInit(pvValue);
    return PropVariantCopy(pvValue, &m_value);
}

SHIM_IUNKNOWN_IMPL(CEventQueue, IMFMediaEventQueue)

std::vector<ComPtr<CAsyncResult>> CEventQueue::DrainLocked() {
    std::vector<ComPtr<CAsyncResult>> toInvoke;
    while (!m_events.empty() && !m_pending.empty()) {
        ComPtr<IMFMediaEvent> event = m_events.front(); m_events.pop_front();
        PendingCallback pending = m_pending.front(); m_pending.pop_front();
        ComPtr<CAsyncResult> result(
            new CAsyncResult(event.Get(), pending.callback.Get(), pending.state.Get()));
        result->SetStatus(S_OK);
        toInvoke.push_back(result);
    }
    return toInvoke;
}

HRESULT STDMETHODCALLTYPE CEventQueue::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
    if (!ppEvent) return E_POINTER;
    *ppEvent = nullptr;
    std::unique_lock<std::mutex> lock_(m_lock);
    if (dwFlags & MF_EVENT_FLAG_NO_WAIT) {
        if (m_events.empty())
            return m_shutdown ? MF_E_SHUTDOWN : MF_E_NO_EVENTS_AVAILABLE;
    } else {
        m_cv.wait(lock_, [&] { return !m_events.empty() || m_shutdown; });
        if (m_events.empty()) return MF_E_SHUTDOWN;
    }
    *ppEvent = m_events.front().Detach();
    m_events.pop_front();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CEventQueue::BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) {
    if (!pCallback) return E_POINTER;
    std::vector<ComPtr<CAsyncResult>> toInvoke;
    {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        PendingCallback pending;
        pending.callback = ComPtr<IMFAsyncCallback>(pCallback);
        pending.callback->AddRef();
        if (punkState) {
            pending.state = ComPtr<IUnknown>(punkState);
            pending.state->AddRef();
        }
        m_pending.push_back(pending);
        toInvoke = DrainLocked();
    }
    for (auto& r : toInvoke) InvokeCallbackAsync(r.Get());
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CEventQueue::EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) {
    if (!pResult || !ppEvent) return E_POINTER;
    *ppEvent = nullptr;
    HRESULT hr = pResult->GetStatus();
    if (FAILED(hr)) return hr;
    ComPtr<IUnknown> obj;
    hr = pResult->GetObject(obj.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !obj) return MF_E_NO_EVENTS_AVAILABLE;
    return obj->QueryInterface(IID_IMFMediaEvent, (void**)ppEvent);
}
HRESULT STDMETHODCALLTYPE CEventQueue::QueueEvent(IMFMediaEvent* pEvent) {
    if (!pEvent) return E_POINTER;
    std::vector<ComPtr<CAsyncResult>> toInvoke;
    {
        std::lock_guard<std::mutex> lock_(m_lock);
        if (m_shutdown) return MF_E_SHUTDOWN;
        ComPtr<IMFMediaEvent> held(pEvent); held->AddRef();
        m_events.push_back(held);
        toInvoke = DrainLocked();
    }
    m_cv.notify_all();
    for (auto& r : toInvoke) InvokeCallbackAsync(r.Get());
    return S_OK;
}
HRESULT CEventQueue::QueueEventParams(MediaEventType met, REFGUID extended,
                                      HRESULT status, const PROPVARIANT* value) {
    ComPtr<CMediaEvent> event(new CMediaEvent(met, extended, status, value));
    return QueueEvent(event.Get());
}
HRESULT STDMETHODCALLTYPE CEventQueue::QueueEventParamVar(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, const PROPVARIANT* pvValue) {
    return QueueEventParams(met, guidExtendedType, hrStatus, pvValue);
}
HRESULT STDMETHODCALLTYPE CEventQueue::QueueEventParamUnk(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, IUnknown* pUnk) {
    PROPVARIANT pv; PropVariantInit(&pv);
    pv.vt = VT_UNKNOWN; pv.punkVal = pUnk;
    return QueueEventParams(met, guidExtendedType, hrStatus, &pv);
}
HRESULT STDMETHODCALLTYPE CEventQueue::Shutdown() {
    std::vector<ComPtr<CAsyncResult>> toInvoke;
    {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_shutdown = true;
        m_events.clear();
        while (!m_pending.empty()) {
            PendingCallback pending = m_pending.front(); m_pending.pop_front();
            ComPtr<CAsyncResult> result(
                new CAsyncResult(nullptr, pending.callback.Get(), pending.state.Get()));
            result->SetStatus(MF_E_SHUTDOWN);
            toInvoke.push_back(result);
        }
    }
    m_cv.notify_all();
    for (auto& r : toInvoke) InvokeCallbackAsync(r.Get());
    return S_OK;
}

// ============================================================================
// Descriptors
// ============================================================================
CMediaTypeHandler::CMediaTypeHandler(std::vector<ComPtr<IMFMediaType>> types)
    : m_types(std::move(types)) {
    if (!m_types.empty()) m_current = m_types[0];
}
SHIM_IUNKNOWN_IMPL(CMediaTypeHandler, IMFMediaTypeHandler)
HRESULT STDMETHODCALLTYPE CMediaTypeHandler::IsMediaTypeSupported(IMFMediaType* pMediaType, IMFMediaType** ppMediaType) {
    if (ppMediaType) *ppMediaType = nullptr;
    if (!pMediaType) return E_POINTER;
    for (auto& t : m_types) {
        DWORD flags = 0;
        if (t->IsEqual(pMediaType, &flags) == S_OK) return S_OK;
    }
    if (ppMediaType && m_current) {
        *ppMediaType = m_current.Get();
        (*ppMediaType)->AddRef();
    }
    return MF_E_INVALIDMEDIATYPE;
}
HRESULT STDMETHODCALLTYPE CMediaTypeHandler::GetMediaTypeCount(DWORD* pdwTypeCount) {
    if (!pdwTypeCount) return E_POINTER;
    *pdwTypeCount = (DWORD)m_types.size();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaTypeHandler::GetMediaTypeByIndex(DWORD dwIndex, IMFMediaType** ppType) {
    if (!ppType) return E_POINTER;
    *ppType = nullptr;
    if (dwIndex >= m_types.size()) return MF_E_NO_MORE_TYPES;
    return CloneMediaType(m_types[dwIndex].Get(), ppType);
}
HRESULT STDMETHODCALLTYPE CMediaTypeHandler::SetCurrentMediaType(IMFMediaType* pMediaType) {
    if (!pMediaType) return E_POINTER;
    HRESULT hr = IsMediaTypeSupported(pMediaType, nullptr);
    if (FAILED(hr)) return hr;
    return CloneMediaType(pMediaType, m_current.ReleaseAndGetAddressOf());
}
HRESULT STDMETHODCALLTYPE CMediaTypeHandler::GetCurrentMediaType(IMFMediaType** ppMediaType) {
    if (!ppMediaType) return E_POINTER;
    *ppMediaType = nullptr;
    if (!m_current) return MF_E_NOT_INITIALIZED;
    return CloneMediaType(m_current.Get(), ppMediaType);
}
HRESULT STDMETHODCALLTYPE CMediaTypeHandler::GetMajorType(GUID* pguidMajorType) {
    if (!pguidMajorType) return E_POINTER;
    if (!m_current) return MF_E_NOT_INITIALIZED;
    return m_current->GetGUID(MF_MT_MAJOR_TYPE, pguidMajorType);
}

CStreamDescriptor::CStreamDescriptor(DWORD id, std::vector<ComPtr<IMFMediaType>> types)
    : m_id(id), m_handler(new CMediaTypeHandler(std::move(types))) {}
HRESULT STDMETHODCALLTYPE CStreamDescriptor::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFStreamDescriptor)) {
        *ppv = static_cast<IMFStreamDescriptor*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CStreamDescriptor::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CStreamDescriptor::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CStreamDescriptor)
HRESULT STDMETHODCALLTYPE CStreamDescriptor::GetStreamIdentifier(DWORD* pdwStreamIdentifier) {
    if (!pdwStreamIdentifier) return E_POINTER;
    *pdwStreamIdentifier = m_id;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CStreamDescriptor::GetMediaTypeHandler(IMFMediaTypeHandler** ppMediaTypeHandler) {
    if (!ppMediaTypeHandler) return E_POINTER;
    *ppMediaTypeHandler = m_handler.Get();
    (*ppMediaTypeHandler)->AddRef();
    return S_OK;
}

CPresentationDescriptor::CPresentationDescriptor(
        std::vector<ComPtr<IMFStreamDescriptor>> streams, std::vector<bool> selected)
    : m_streams(std::move(streams)), m_selected(std::move(selected)) {
    m_selected.resize(m_streams.size(), true);
}
HRESULT STDMETHODCALLTYPE CPresentationDescriptor::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFPresentationDescriptor)) {
        *ppv = static_cast<IMFPresentationDescriptor*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CPresentationDescriptor::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CPresentationDescriptor::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CPresentationDescriptor)
HRESULT STDMETHODCALLTYPE CPresentationDescriptor::GetStreamDescriptorCount(DWORD* pdwDescriptorCount) {
    if (!pdwDescriptorCount) return E_POINTER;
    *pdwDescriptorCount = (DWORD)m_streams.size();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CPresentationDescriptor::GetStreamDescriptorByIndex(DWORD dwIndex, BOOL* pfSelected, IMFStreamDescriptor** ppDescriptor) {
    if (!ppDescriptor) return E_POINTER;
    *ppDescriptor = nullptr;
    if (dwIndex >= m_streams.size()) return E_INVALIDARG;
    if (pfSelected) *pfSelected = m_selected[dwIndex] ? TRUE : FALSE;
    *ppDescriptor = m_streams[dwIndex].Get();
    (*ppDescriptor)->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CPresentationDescriptor::SelectStream(DWORD dwDescriptorIndex) {
    if (dwDescriptorIndex >= m_streams.size()) return E_INVALIDARG;
    m_selected[dwDescriptorIndex] = true;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CPresentationDescriptor::DeselectStream(DWORD dwDescriptorIndex) {
    if (dwDescriptorIndex >= m_streams.size()) return E_INVALIDARG;
    m_selected[dwDescriptorIndex] = false;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CPresentationDescriptor::Clone(IMFPresentationDescriptor** ppPresentationDescriptor) {
    if (!ppPresentationDescriptor) return E_POINTER;
    ComPtr<CPresentationDescriptor> clone(
        new CPresentationDescriptor(m_streams, m_selected));
    m_attrs.CloneInto(clone->m_attrs);
    *ppPresentationDescriptor = clone.Detach();
    return S_OK;
}

// ============================================================================
// Factories + format helpers
// ============================================================================
HRESULT CreateAttributes(IMFAttributes** ppAttributes) {
    if (!ppAttributes) return E_POINTER;
    *ppAttributes = new CAttributes();
    return S_OK;
}
HRESULT CreateMediaType(IMFMediaType** ppType) {
    if (!ppType) return E_POINTER;
    *ppType = new CMediaType();
    return S_OK;
}
HRESULT CreateSample(IMFSample** ppSample) {
    if (!ppSample) return E_POINTER;
    *ppSample = new CSample();
    return S_OK;
}
HRESULT CreateMemoryBuffer(DWORD cbMaxLength, DWORD /*cbAlignment*/, IMFMediaBuffer** ppBuffer) {
    if (!ppBuffer) return E_POINTER;
    *ppBuffer = new CBuffer(cbMaxLength);
    return S_OK;
}

namespace {
// Bytes per pixel * 8 for the formats MFCreate2DMediaBuffer/MFCalculateImageSize
// are commonly called with. Returns 0 for unknown fourcc.
int BitsPerPixelForFourcc(DWORD fourcc) {
    // fourcc is a subtype-GUID Data1 value: chars little-endian, e.g.
    // 'NV12' -> 0x3231564E. Explicit hex avoids multi-char literal pitfalls.
    switch (fourcc) {
    case 0x3231564E: /* NV12 */ case 0x32315659: /* YV12 */
    case 0x30323449: /* I420 */ case 0x56555949: /* IYUV */
        return 12; // 4:2:0, 1.5 bytes/px
    case 0x32595559: /* YUY2 */ case 0x59565955: /* UYVY */
        return 16;
    case 0x30303859: /* Y800 */ case 0x59455247: /* GREY */
        return 8;
    default: return 0;
    }
}
DWORD FourccFromGuid(REFGUID subtype) {
    // FourCC GUIDs carry the fourcc in Data1 (little-endian chars).
    if (subtype.Data2 == 0x0000 && subtype.Data3 == 0x0010)
        return subtype.Data1;
    return 0;
}
} // namespace

HRESULT GetStrideForBitmapInfoHeader(DWORD format, DWORD width, LONG* pStride) {
    if (!pStride) return E_POINTER;
    // format is a BI_* compression or a FourCC. RGB formats are bottom-up
    // (negative stride) in MF convention; YUV formats top-down.
    int bpp = 0;
    bool bottomUp = false;
    switch (format) {
    case BI_RGB: bpp = 32; bottomUp = true; break; // assume 32bpp BI_RGB
    case 0x32595559: /* YUY2 */ case 0x59565955: /* UYVY */ bpp = 16; break;
    case 0x3231564E: /* NV12 */ case 0x32315659: /* YV12 */
    case 0x30323449: /* I420 */ bpp = 8; break; // luma stride = width
    case 0x32335247: /* GR32 */ bpp = 32; break;
    default: {
        // Try interpreting format as a subtype Data1 fourcc.
        int bits = BitsPerPixelForFourcc(format);
        if (!bits) return MF_E_INVALIDMEDIATYPE;
        bpp = bits == 12 ? 8 : bits; // planar 4:2:0 luma stride
        break;
    }
    }
    LONG stride = (LONG)(((uint64_t)width * bpp + 7) / 8);
    // Bitmap rows are DWORD-aligned.
    stride = (stride + 3) & ~3L;
    *pStride = bottomUp ? -stride : stride;
    return S_OK;
}

HRESULT CalculateImageSize(REFGUID subtype, UINT32 width, UINT32 height, UINT32* pcbImageSize) {
    if (!pcbImageSize) return E_POINTER;
    *pcbImageSize = 0;
    if (IsEqualGUID(subtype, MFVideoFormat_NV12) ||
        IsEqualGUID(subtype, MFVideoFormat_YV12) ||
        IsEqualGUID(subtype, MFVideoFormat_I420) ||
        IsEqualGUID(subtype, MFVideoFormat_IYUV)) {
        uint64_t size = (uint64_t)width * height * 3 / 2;
        *pcbImageSize = (UINT32)size;
        return S_OK;
    }
    if (IsEqualGUID(subtype, MFVideoFormat_RGB32) ||
        IsEqualGUID(subtype, MFVideoFormat_ARGB32)) {
        *pcbImageSize = width * height * 4;
        return S_OK;
    }
    if (IsEqualGUID(subtype, MFVideoFormat_RGB24)) {
        *pcbImageSize = ((width * 3 + 3) & ~3u) * height;
        return S_OK;
    }
    if (IsEqualGUID(subtype, MFVideoFormat_RGB565) ||
        IsEqualGUID(subtype, MFVideoFormat_RGB555) ||
        IsEqualGUID(subtype, MFVideoFormat_YUY2) ||
        IsEqualGUID(subtype, MFVideoFormat_UYVY)) {
        *pcbImageSize = width * height * 2;
        return S_OK;
    }
    if (IsEqualGUID(subtype, MFVideoFormat_RGB8)) {
        *pcbImageSize = width * height;
        return S_OK;
    }
    DWORD fourcc = FourccFromGuid(subtype);
    int bits = fourcc ? BitsPerPixelForFourcc(fourcc) : 0;
    if (bits == 12) { *pcbImageSize = (UINT32)((uint64_t)width * height * 3 / 2); return S_OK; }
    if (bits) { *pcbImageSize = (UINT32)((uint64_t)width * height * bits / 8); return S_OK; }
    return MF_E_INVALIDMEDIATYPE;
}

HRESULT Create2DBuffer(DWORD width, DWORD height, DWORD fourcc, BOOL bottomUp, IMFMediaBuffer** ppBuffer) {
    if (!ppBuffer) return E_POINTER;
    *ppBuffer = nullptr;
    // Reconstruct a subtype GUID from the fourcc to size the buffer.
    GUID subtype = { fourcc, 0x0000, 0x0010,
                     {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} };
    UINT32 size = 0;
    HRESULT hr = CalculateImageSize(subtype, width, height, &size);
    if (FAILED(hr)) return hr;
    LONG pitch = 0;
    hr = GetStrideForBitmapInfoHeader(fourcc, width, &pitch);
    if (FAILED(hr)) pitch = (LONG)width;
    if (pitch < 0) pitch = -pitch;
    *ppBuffer = new CBuffer(width, height, fourcc, bottomUp, size, pitch);
    return S_OK;
}

HRESULT CreatePresentationDescriptor(DWORD count, IMFStreamDescriptor** descriptors,
                                     IMFPresentationDescriptor** ppDescriptor) {
    if (!ppDescriptor || (!descriptors && count)) return E_POINTER;
    std::vector<ComPtr<IMFStreamDescriptor>> streams;
    for (DWORD i = 0; i < count; i++) {
        if (!descriptors[i]) return E_INVALIDARG;
        ComPtr<IMFStreamDescriptor> held(descriptors[i]); held->AddRef();
        streams.push_back(held);
    }
    std::vector<bool> selected(count, true);
    ComPtr<CPresentationDescriptor> pd(
        new CPresentationDescriptor(std::move(streams), std::move(selected)));
    *ppDescriptor = pd.Detach();
    return S_OK;
}

HRESULT CreateStreamDescriptor(DWORD id, DWORD count, IMFMediaType** types,
                               IMFStreamDescriptor** ppDescriptor) {
    if (!ppDescriptor || (!types && count)) return E_POINTER;
    std::vector<ComPtr<IMFMediaType>> mediaTypes;
    for (DWORD i = 0; i < count; i++) {
        if (!types[i]) return E_INVALIDARG;
        ComPtr<IMFMediaType> held(types[i]); held->AddRef();
        mediaTypes.push_back(held);
    }
    ComPtr<CStreamDescriptor> sd(new CStreamDescriptor(id, std::move(mediaTypes)));
    *ppDescriptor = sd.Detach();
    return S_OK;
}

HRESULT CreateEventQueue(IMFMediaEventQueue** ppQueue) {
    if (!ppQueue) return E_POINTER;
    *ppQueue = new CEventQueue();
    return S_OK;
}

HRESULT CreateAsyncResult(IUnknown* object, IMFAsyncCallback* callback,
                          IUnknown* state, IMFAsyncResult** ppResult) {
    if (!ppResult) return E_POINTER;
    *ppResult = new CAsyncResult(object, callback, state);
    return S_OK;
}

// ============================================================================
// Subtype <-> codec mapping (GUIDs mirror MftDecoder.cpp / MftPerCodec.cpp)
// ============================================================================
namespace {
GUID FourccGuid(char a, char b, char c, char d) {
    GUID g = { (DWORD)((BYTE)a | ((BYTE)b << 8) | ((BYTE)c << 16) | ((BYTE)d << 24)),
               0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} };
    return g;
}
GUID WaveTagGuid(DWORD tag) {
    GUID g = { tag, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} };
    return g;
}
const GUID kGuidVorbis = { 0x8d2fd10b, 0x5841, 0x4a6b,
                           {0x89, 0x05, 0x58, 0x8f, 0xec, 0x1a, 0xde, 0xd9} };
const GUID kGuidTrueHd = { 0xeb27cec4, 0x163e, 0x4ca3,
                           {0x8b, 0x74, 0x8e, 0x25, 0xf9, 0x1b, 0x51, 0x7e} };

struct CodecSubtype { AVCodecID codec; GUID subtype; bool video; };
std::vector<CodecSubtype> CodecSubtypeTable() {
    std::vector<CodecSubtype> t;
    auto V = [&](AVCodecID c, GUID g) { t.push_back({c, g, true}); };
    auto A = [&](AVCodecID c, GUID g) { t.push_back({c, g, false}); };
    V(AV_CODEC_ID_H264, FourccGuid('H','2','6','4'));
    V(AV_CODEC_ID_HEVC, FourccGuid('H','E','V','C'));
    V(AV_CODEC_ID_AV1, FourccGuid('A','V','0','1'));
    V(AV_CODEC_ID_VP9, FourccGuid('V','P','9','0'));
    V(AV_CODEC_ID_VP8, FourccGuid('V','P','8','0'));
    V(AV_CODEC_ID_VP6F, FourccGuid('V','P','6','F'));
    V(AV_CODEC_ID_THEORA, FourccGuid('T','H','E','O'));
    V(AV_CODEC_ID_MPEG2VIDEO, MFVideoFormat_MPEG2);
    V(AV_CODEC_ID_MPEG1VIDEO, MFVideoFormat_MPG1);
    V(AV_CODEC_ID_MPEG4, MFVideoFormat_MP4V);
    V(AV_CODEC_ID_MSMPEG4V3, FourccGuid('M','P','4','3'));
    V(AV_CODEC_ID_MSMPEG4V2, FourccGuid('M','P','4','2'));
    V(AV_CODEC_ID_WMV1, FourccGuid('W','M','V','1'));
    V(AV_CODEC_ID_WMV2, FourccGuid('W','M','V','2'));
    V(AV_CODEC_ID_WMV3, FourccGuid('W','M','V','3'));
    V(AV_CODEC_ID_VC1, FourccGuid('W','V','C','1'));
    V(AV_CODEC_ID_H263, FourccGuid('H','2','6','3'));
    V(AV_CODEC_ID_FLV1, FourccGuid('F','L','V','1'));
    V(AV_CODEC_ID_PRORES, FourccGuid('a','p','c','n'));
    V(AV_CODEC_ID_PRORES_RAW, FourccGuid('a','p','r','h'));
    V(AV_CODEC_ID_DNXHD, FourccGuid('A','V','d','n'));
    V(AV_CODEC_ID_CFHD, FourccGuid('C','F','H','D'));
    V(AV_CODEC_ID_MJPEG, FourccGuid('M','J','P','G'));
    V(AV_CODEC_ID_DVVIDEO, FourccGuid('d','v','s','d'));
    V(AV_CODEC_ID_HUFFYUV, FourccGuid('H','F','Y','U'));
    V(AV_CODEC_ID_FFV1, FourccGuid('F','F','V','1'));
    V(AV_CODEC_ID_UTVIDEO, FourccGuid('U','L','Y','2'));
    V(AV_CODEC_ID_DIRAC, FourccGuid('d','r','a','c'));
    V(AV_CODEC_ID_JPEG2000, FourccGuid('m','j','p','2'));
    V(AV_CODEC_ID_RV30, FourccGuid('R','V','3','0'));
    V(AV_CODEC_ID_RV40, FourccGuid('R','V','4','0'));
    V(AV_CODEC_ID_CINEPAK, FourccGuid('c','v','i','d'));
    V(AV_CODEC_ID_INDEO3, FourccGuid('I','V','3','2'));
    V(AV_CODEC_ID_INDEO4, FourccGuid('I','V','4','1'));
    V(AV_CODEC_ID_INDEO5, FourccGuid('I','V','5','0'));
    V(AV_CODEC_ID_BINKVIDEO, FourccGuid('B','I','K','i'));
    V(AV_CODEC_ID_AVS2, FourccGuid('A','V','S','2'));
    V(AV_CODEC_ID_AVS3, FourccGuid('A','V','S','3'));
    V(AV_CODEC_ID_EVC, FourccGuid('E','V','C','1'));
    V(AV_CODEC_ID_LCEVC, FourccGuid('L','C','E','V'));
    V(AV_CODEC_ID_VVC, FourccGuid('V','V','C','1'));
    V(AV_CODEC_ID_WEBP, FourccGuid('W','E','B','P'));
    V(AV_CODEC_ID_JPEGXL, FourccGuid('J','X','L',' '));
    V(AV_CODEC_ID_QOI, FourccGuid('Q','O','I',' '));
    A(AV_CODEC_ID_OPUS, WaveTagGuid(0x704F));
    A(AV_CODEC_ID_FLAC, WaveTagGuid(0xF1AC));
    A(AV_CODEC_ID_ALAC, WaveTagGuid(0x6C61));
    A(AV_CODEC_ID_VORBIS, kGuidVorbis);
    A(AV_CODEC_ID_AC3, MFAudioFormat_Dolby_AC3);
    A(AV_CODEC_ID_EAC3, MFAudioFormat_Dolby_DDPlus);
    A(AV_CODEC_ID_TRUEHD, kGuidTrueHd);
    A(AV_CODEC_ID_MLP, FourccGuid('m','l','p','a'));
    A(AV_CODEC_ID_DTS, WaveTagGuid(0x2001));
    A(AV_CODEC_ID_WAVPACK, WaveTagGuid(0x5756));
    A(AV_CODEC_ID_APE, WaveTagGuid(0x4150));
    A(AV_CODEC_ID_TTA, WaveTagGuid(0x77A1));
    A(AV_CODEC_ID_MUSEPACK8, FourccGuid('M','P','C','8'));
    A(AV_CODEC_ID_AAC, WaveTagGuid(0x1610));
    A(AV_CODEC_ID_MP3, WaveTagGuid(0x0055));
    A(AV_CODEC_ID_MP2, WaveTagGuid(0x0050));
    A(AV_CODEC_ID_WMAV1, WaveTagGuid(0x0160));
    A(AV_CODEC_ID_WMAV2, WaveTagGuid(0x0161));
    A(AV_CODEC_ID_WMAPRO, WaveTagGuid(0x0162));
    A(AV_CODEC_ID_WMALOSSLESS, WaveTagGuid(0x0163));
    A(AV_CODEC_ID_AMR_NB, WaveTagGuid(0x7361));
    A(AV_CODEC_ID_AMR_WB, WaveTagGuid(0x7362));
    A(AV_CODEC_ID_SPEEX, WaveTagGuid(0xA109));
    A(AV_CODEC_ID_ADPCM_MS, WaveTagGuid(0x0002));
    A(AV_CODEC_ID_ADPCM_IMA_WAV, WaveTagGuid(0x0011));
    A(AV_CODEC_ID_PCM_ALAW, WaveTagGuid(0x0006));
    A(AV_CODEC_ID_PCM_MULAW, WaveTagGuid(0x0007));
    A(AV_CODEC_ID_GSM_MS, WaveTagGuid(0x0031));
    A(AV_CODEC_ID_COOK, FourccGuid('c','o','o','k'));
    A(AV_CODEC_ID_AC4, FourccGuid('a','c','-','4'));
    A(AV_CODEC_ID_MPEGH_3D_AUDIO, FourccGuid('m','h','a','1'));
    A(AV_CODEC_ID_DSD_MSBF, FourccGuid('D','S','D',' '));
    return t;
}
const std::vector<CodecSubtype>& CodecSubtypes() {
    static const std::vector<CodecSubtype> table = CodecSubtypeTable();
    return table;
}
} // namespace

GUID SubtypeForCodecId(AVCodecID codecId, bool video) {
    for (const auto& e : CodecSubtypes())
        if (e.codec == codecId) return e.subtype;
    // Raw / PCM fallbacks.
    if (video) return MFVideoFormat_NV12;
    switch (codecId) {
    case AV_CODEC_ID_PCM_F32LE: case AV_CODEC_ID_PCM_F64LE:
        return MFAudioFormat_Float;
    default:
        return MFAudioFormat_PCM;
    }
}

AVCodecID CodecIdForSubtype(REFGUID subtype, bool* isVideo) {
    // Aliases the generic decoder also accepts (MftDecoder.cpp).
    if (IsEqualGUID(subtype, FourccGuid('A','V','C','1'))) { if (isVideo) *isVideo = true; return AV_CODEC_ID_H264; }
    if (IsEqualGUID(subtype, FourccGuid('H','V','C','1')) ||
        IsEqualGUID(subtype, FourccGuid('H','E','V','1'))) { if (isVideo) *isVideo = true; return AV_CODEC_ID_HEVC; }
    if (IsEqualGUID(subtype, FourccGuid('A','V','I','F'))) { if (isVideo) *isVideo = true; return AV_CODEC_ID_AV1; }
    if (IsEqualGUID(subtype, FourccGuid('H','2','6','6'))) { if (isVideo) *isVideo = true; return AV_CODEC_ID_VVC; }
    if (IsEqualGUID(subtype, MFVideoFormat_M4S2) ||
        IsEqualGUID(subtype, FourccGuid('X','V','I','D')) ||
        IsEqualGUID(subtype, FourccGuid('D','I','V','X')) ||
        IsEqualGUID(subtype, FourccGuid('D','X','5','0'))) { if (isVideo) *isVideo = true; return AV_CODEC_ID_MPEG4; }
    if (IsEqualGUID(subtype, FourccGuid('a','p','c','h')) ||
        IsEqualGUID(subtype, FourccGuid('a','p','c','s')) ||
        IsEqualGUID(subtype, FourccGuid('a','p','c','o')) ||
        IsEqualGUID(subtype, FourccGuid('a','p','4','h')) ||
        IsEqualGUID(subtype, FourccGuid('a','p','4','x'))) { if (isVideo) *isVideo = true; return AV_CODEC_ID_PRORES; }
    if (IsEqualGUID(subtype, FourccGuid('d','v','h','d')) ||
        IsEqualGUID(subtype, FourccGuid('d','v','s','l'))) { if (isVideo) *isVideo = true; return AV_CODEC_ID_DVVIDEO; }
    if (IsEqualGUID(subtype, FourccGuid('U','L','Y','0')) ||
        IsEqualGUID(subtype, FourccGuid('U','L','R','G')) ||
        IsEqualGUID(subtype, FourccGuid('U','L','R','A'))) { if (isVideo) *isVideo = true; return AV_CODEC_ID_UTVIDEO; }
    if (IsEqualGUID(subtype, FourccGuid('x','H','E','A'))) { if (isVideo) *isVideo = false; return AV_CODEC_ID_AAC; }
    if (IsEqualGUID(subtype, MFAudioFormat_PCM)) { if (isVideo) *isVideo = false; return AV_CODEC_ID_PCM_S16LE; }
    if (IsEqualGUID(subtype, MFAudioFormat_Float)) { if (isVideo) *isVideo = false; return AV_CODEC_ID_PCM_F32LE; }
    if (IsEqualGUID(subtype, MFVideoFormat_NV12) ||
        IsEqualGUID(subtype, MFVideoFormat_RGB32) ||
        IsEqualGUID(subtype, MFVideoFormat_YV12) ||
        IsEqualGUID(subtype, MFVideoFormat_I420) ||
        IsEqualGUID(subtype, MFVideoFormat_YUY2) ||
        IsEqualGUID(subtype, MFVideoFormat_UYVY)) { if (isVideo) *isVideo = true; return AV_CODEC_ID_RAWVIDEO; }
    for (const auto& e : CodecSubtypes()) {
        if (IsEqualGUID(e.subtype, subtype)) {
            if (isVideo) *isVideo = e.video;
            return e.codec;
        }
    }
    return AV_CODEC_ID_NONE;
}

bool IsRawSubtype(REFGUID subtype) {
    return IsEqualGUID(subtype, MFVideoFormat_NV12) ||
           IsEqualGUID(subtype, MFVideoFormat_RGB32) ||
           IsEqualGUID(subtype, MFVideoFormat_ARGB32) ||
           IsEqualGUID(subtype, MFVideoFormat_RGB24) ||
           IsEqualGUID(subtype, MFVideoFormat_RGB565) ||
           IsEqualGUID(subtype, MFVideoFormat_RGB555) ||
           IsEqualGUID(subtype, MFVideoFormat_YV12) ||
           IsEqualGUID(subtype, MFVideoFormat_I420) ||
           IsEqualGUID(subtype, MFVideoFormat_IYUV) ||
           IsEqualGUID(subtype, MFVideoFormat_YUY2) ||
           IsEqualGUID(subtype, MFVideoFormat_UYVY) ||
           IsEqualGUID(subtype, MFAudioFormat_PCM) ||
           IsEqualGUID(subtype, MFAudioFormat_Float);
}

HRESULT BuildNativeMediaType(AVStream* stream, IMFMediaType** ppType) {
    if (!stream || !ppType) return E_POINTER;
    *ppType = nullptr;
    AVCodecParameters* par = stream->codecpar;
    bool video = par->codec_type == AVMEDIA_TYPE_VIDEO;
    bool audio = par->codec_type == AVMEDIA_TYPE_AUDIO;
    if (!video && !audio) return MF_E_INVALIDMEDIATYPE;

    ComPtr<CMediaType> type(new CMediaType());
    type->SetGUID(MF_MT_MAJOR_TYPE, video ? MFMediaType_Video : MFMediaType_Audio);
    GUID subtype = SubtypeForCodecId(par->codec_id, video);
    // ProRes flavour from the stream tag when present (apch/apcn/...).
    if (par->codec_id == AV_CODEC_ID_PRORES && par->codec_tag) {
        char tag[5] = { (char)(par->codec_tag & 0xFF), (char)((par->codec_tag >> 8) & 0xFF),
                        (char)((par->codec_tag >> 16) & 0xFF), (char)((par->codec_tag >> 24) & 0xFF), 0 };
        if (tag[0] == 'a' && tag[1] == 'p') subtype = FourccGuid(tag[0], tag[1], tag[2], tag[3]);
    }
    type->SetGUID(MF_MT_SUBTYPE, subtype);
    type->SetUINT32(MF_MT_COMPRESSED, IsRawSubtype(subtype) ? 0 : 1);
    type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, 0);
    type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT,
                    (par->codec_id == AV_CODEC_ID_MJPEG ||
                     par->codec_id == AV_CODEC_ID_PCM_S16LE) ? 1 : 0);
    if (par->bit_rate > 0)
        type->SetUINT32(MF_MT_AVG_BITRATE, (UINT32)par->bit_rate);
    if (par->extradata && par->extradata_size > 0) {
        type->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, par->extradata,
                      (UINT32)par->extradata_size);
        type->SetBlob(MF_MT_USER_DATA, par->extradata, (UINT32)par->extradata_size);
    }
    if (video) {
        if (par->width > 0 && par->height > 0) {
            UINT64 packed = ((UINT64)(UINT32)par->width << 32) | (UINT32)par->height;
            type->SetUINT64(MF_MT_FRAME_SIZE, packed);
            UINT32 imageSize = 0;
            if (SUCCEEDED(CalculateImageSize(MFVideoFormat_NV12,
                                             (UINT32)par->width, (UINT32)par->height,
                                             &imageSize)))
                type->SetUINT32(MF_MT_SAMPLE_SIZE, imageSize);
            type->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)par->width);
        }
        AVRational fps = stream->avg_frame_rate.num ? stream->avg_frame_rate
                                                    : stream->r_frame_rate;
        if (fps.num > 0 && fps.den > 0) {
            UINT64 packed = ((UINT64)(UINT32)fps.num << 32) | (UINT32)fps.den;
            type->SetUINT64(MF_MT_FRAME_RATE, packed);
        }
        AVRational sar = par->sample_aspect_ratio;
        UINT64 parPacked = ((UINT64)(UINT32)(sar.num > 0 ? sar.num : 1) << 32) |
                           (UINT32)(sar.den > 0 ? sar.den : 1);
        type->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, parPacked);
        type->SetUINT32(MF_MT_INTERLACE_MODE,
                        par->field_order > AV_FIELD_PROGRESSIVE
                            ? MFVideoInterlace_MixedInterlaceOrProgressive
                            : MFVideoInterlace_Progressive);
    } else {
        int channels = par->ch_layout.nb_channels;
        if (channels > 0) type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)channels);
        if (par->sample_rate > 0)
            type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)par->sample_rate);
        int bits = par->bits_per_coded_sample ? par->bits_per_coded_sample
                                              : par->bits_per_raw_sample;
        if (bits > 0) type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, (UINT32)bits);
        if (par->bit_rate > 0)
            type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32)(par->bit_rate / 8));
        if (par->block_align > 0)
            type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, (UINT32)par->block_align);
        if (par->ch_layout.order == AV_CHANNEL_ORDER_NATIVE && par->ch_layout.u.mask)
            type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, (UINT32)par->ch_layout.u.mask);
    }
    *ppType = type.Detach();
    return S_OK;
}

HRESULT MakeSampleFromPacket(AVPacket* pkt, AVRational timeBase, IMFSample** ppSample) {
    if (!pkt || !ppSample) return E_POINTER;
    *ppSample = nullptr;
    ComPtr<CSample> sample(new CSample());
    ComPtr<CBuffer> buffer(new CBuffer((DWORD)std::max(0, pkt->size)));
    if (pkt->size > 0) {
        BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
        buffer->Lock(&dest, &maxLen, &curLen);
        memcpy(dest, pkt->data, (size_t)pkt->size);
        buffer->Unlock();
        buffer->SetCurrentLength((DWORD)pkt->size);
    }
    sample->AddBuffer(buffer.Get());
    int64_t pts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
    sample->SetSampleTime(RescaleTo100ns(pts, timeBase));
    if (pkt->duration > 0)
        sample->SetSampleDuration(RescaleTo100ns(pkt->duration, timeBase));
    if (pkt->flags & AV_PKT_FLAG_KEY)
        sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
    *ppSample = sample.Detach();
    return S_OK;
}

// ============================================================================
// ShimDemux
// ============================================================================
ShimDemux::~ShimDemux() {
    std::lock_guard<std::mutex> lock_(lock);
    CloseLocked();
}
void ShimDemux::FlushQueuesLocked() {
    for (auto& q : queues) {
        for (AVPacket* pkt : q) av_packet_free(&pkt);
        q.clear();
    }
}
void ShimDemux::CloseLocked() {
    FlushQueuesLocked();
    if (fmt) {
        // Detach custom AVIO before closing so avformat does not free it.
        if (avio) fmt->pb = nullptr;
        avformat_close_input(&fmt);
    }
    if (avio) {
        avio_context_free(&avio); // frees avioBuffer too
        avioBuffer = nullptr;
    }
    byteStream.Reset();
}
int ShimDemux::ExposedIndexForAvIndex(int avIndex) const {
    for (size_t i = 0; i < streams.size(); i++)
        if (streams[i].avIndex == avIndex) return (int)i;
    return -1;
}
AVPacket* ShimDemux::NextPacketLocked(int wantAvIndex,
                                      const std::vector<bool>* selectedByAvIndex) {
    auto wanted = [&](int avIndex) {
        if (ExposedIndexForAvIndex(avIndex) < 0) return false;
        if (selectedByAvIndex && avIndex < (int)selectedByAvIndex->size() &&
            !(*selectedByAvIndex)[avIndex])
            return false;
        return wantAvIndex < 0 || avIndex == wantAvIndex;
    };
    // Queued packet for the wanted stream (or any wanted stream) first.
    if (wantAvIndex >= 0) {
        if (wantAvIndex < (int)queues.size() && !queues[wantAvIndex].empty() &&
            wanted(wantAvIndex)) {
            AVPacket* pkt = queues[wantAvIndex].front();
            queues[wantAvIndex].pop_front();
            return pkt;
        }
    } else {
        for (size_t i = 0; i < queues.size(); i++) {
            if (!queues[i].empty() && wanted((int)i)) {
                AVPacket* pkt = queues[i].front();
                queues[i].pop_front();
                return pkt;
            }
        }
    }
    if (eof || !fmt) return nullptr;
    for (;;) {
        AVPacket* pkt = av_packet_alloc();
        if (!pkt) return nullptr;
        int r = av_read_frame(fmt, pkt);
        if (r < 0) {
            av_packet_free(&pkt);
            eof = true;
            // One last check of the queues (packet may have been queued
            // for the wanted stream by an earlier call in another mode).
            if (wantAvIndex >= 0 && wantAvIndex < (int)queues.size() &&
                !queues[wantAvIndex].empty() && wanted(wantAvIndex)) {
                AVPacket* q = queues[wantAvIndex].front();
                queues[wantAvIndex].pop_front();
                return q;
            }
            return nullptr;
        }
        int idx = pkt->stream_index;
        if (ExposedIndexForAvIndex(idx) < 0) {
            av_packet_free(&pkt); // subtitle/data/attachment: not exposed
            continue;
        }
        if (wanted(idx)) return pkt;
        if (idx >= (int)queues.size()) queues.resize(idx + 1);
        // Bound the queue so a deselected stream cannot grow without limit
        // while the caller reads only the other stream.
        if (queues[idx].size() > 4096) {
            AVPacket* old = queues[idx].front();
            queues[idx].pop_front();
            av_packet_free(&old);
        }
        queues[idx].push_back(pkt);
    }
}
HRESULT ShimDemux::SeekLocked(int64_t position100ns) {
    if (!fmt) return MF_E_INVALIDREQUEST;
    FlushQueuesLocked();
    eof = false;
    int64_t target = av_rescale(position100ns, AV_TIME_BASE, 10000000);
    int r = avformat_seek_file(fmt, -1, INT64_MIN, target, INT64_MAX,
                               AVSEEK_FLAG_BACKWARD);
    if (r < 0) r = av_seek_frame(fmt, -1, target, AVSEEK_FLAG_BACKWARD);
    return r < 0 ? MF_E_INVALIDREQUEST : S_OK;
}

namespace {
HRESULT FinishOpenDemux(std::shared_ptr<ShimDemux>& demux) {
    AVFormatContext* fmt = demux->fmt;
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        // Some raw streams still expose usable codecpar; continue.
    }
    demux->queues.resize(fmt->nb_streams);
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        AVStream* stream = fmt->streams[i];
        AVMediaType kind = stream->codecpar->codec_type;
        if (kind != AVMEDIA_TYPE_VIDEO && kind != AVMEDIA_TYPE_AUDIO) continue;
        // Skip attached pictures (album art) -- not a playable video stream.
        if (kind == AVMEDIA_TYPE_VIDEO &&
            (stream->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
        ShimStreamInfo info;
        info.avIndex = (int)i;
        info.video = kind == AVMEDIA_TYPE_VIDEO;
        info.audio = kind == AVMEDIA_TYPE_AUDIO;
        info.codecId = stream->codecpar->codec_id;
        HRESULT hr = BuildNativeMediaType(stream, info.nativeType.ReleaseAndGetAddressOf());
        if (FAILED(hr)) continue;
        demux->streams.push_back(info);
    }
    if (demux->streams.empty()) return MF_E_INVALIDMEDIATYPE;
    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
        demux->duration100ns = av_rescale(fmt->duration, 10000000, AV_TIME_BASE);
    demux->seekable = fmt->pb ? (fmt->pb->seekable & AVIO_SEEKABLE_NORMAL) != 0
                              : true;
    return S_OK;
}

int AvioRead(void* opaque, uint8_t* buf, int bufSize) {
    IMFByteStream* stream = (IMFByteStream*)opaque;
    ULONG read = 0;
    HRESULT hr = stream->Read(buf, (ULONG)bufSize, &read);
    if (FAILED(hr)) return AVERROR(EIO);
    if (read == 0) return AVERROR_EOF;
    return (int)read;
}
int64_t AvioSeek(void* opaque, int64_t offset, int whence) {
    IMFByteStream* stream = (IMFByteStream*)opaque;
    if (whence == AVSEEK_SIZE) {
        QWORD len = 0;
        if (FAILED(stream->GetLength(&len))) return AVERROR(EIO);
        return (int64_t)len;
    }
    QWORD pos = 0;
    HRESULT hr;
    if (whence == SEEK_SET)
        hr = stream->Seek(msoBegin, offset, 0, &pos);
    else if (whence == SEEK_CUR)
        hr = stream->Seek(msoCurrent, offset, 0, &pos);
    else if (whence == SEEK_END) {
        QWORD len = 0;
        if (FAILED(stream->GetLength(&len))) return AVERROR(EIO);
        hr = stream->Seek(msoBegin, (LONGLONG)len + offset, 0, &pos);
    } else {
        return AVERROR(EINVAL);
    }
    if (FAILED(hr)) return AVERROR(EIO);
    return (int64_t)pos;
}
} // namespace

HRESULT OpenDemuxFromUrl(const wchar_t* url, std::shared_ptr<ShimDemux>& out) {
    out.reset();
    if (!url || !*url) return E_INVALIDARG;
    auto demux = std::make_shared<ShimDemux>();
    demux->url = url;
    std::string utf8 = WideToUtf8(url);
    // Plain Windows paths and file: URLs both go to FFmpeg as-is; strip a
    // file:/// prefix FFmpeg would otherwise treat as a protocol path.
    if (utf8.rfind("file:///", 0) == 0) utf8 = utf8.substr(8);
    else if (utf8.rfind("file://", 0) == 0) utf8 = utf8.substr(7);
    int r = avformat_open_input(&demux->fmt, utf8.c_str(), nullptr, nullptr);
    if (r < 0) return MF_E_INVALIDMEDIATYPE;
    HRESULT hr = FinishOpenDemux(demux);
    if (FAILED(hr)) return hr;
    out = demux;
    return S_OK;
}

HRESULT OpenDemuxFromByteStream(IMFByteStream* stream, const wchar_t* urlHint,
                                std::shared_ptr<ShimDemux>& out) {
    out.reset();
    if (!stream) return E_POINTER;
    auto demux = std::make_shared<ShimDemux>();
    if (urlHint) demux->url = urlHint;
    demux->byteStream = ComPtr<IMFByteStream>(stream);
    demux->byteStream->AddRef();
    const int kAvioSize = 64 * 1024;
    demux->avioBuffer = (uint8_t*)av_malloc(kAvioSize);
    if (!demux->avioBuffer) return E_OUTOFMEMORY;
    demux->avio = avio_alloc_context(demux->avioBuffer, kAvioSize, 0,
                                     stream, &AvioRead, nullptr, &AvioSeek);
    if (!demux->avio) {
        av_freep(&demux->avioBuffer);
        return E_OUTOFMEMORY;
    }
    demux->fmt = avformat_alloc_context();
    if (!demux->fmt) return E_OUTOFMEMORY;
    demux->fmt->pb = demux->avio;
    demux->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    int r = avformat_open_input(&demux->fmt, nullptr, nullptr, nullptr);
    if (r < 0) return MF_E_INVALIDMEDIATYPE;
    HRESULT hr = FinishOpenDemux(demux);
    if (FAILED(hr)) return hr;
    out = demux;
    return S_OK;
}

// ============================================================================
// CMediaStream / CMediaSource
// Compressed samples, like Microsoft's own sources and StarPlayer's
// CStarMediaSource (src/MfMediaSource.h): the pipeline inserts a decoder
// MFT (StarPlayer's per-codec/generic decoders accept these subtypes).
// RequestSample demuxes on the caller's thread; no worker thread.
// ============================================================================
CMediaStream::CMediaStream(CMediaSource* source, int exposedIndex,
                           IMFStreamDescriptor* descriptor)
    : m_source(source), m_queue(new CEventQueue()), m_descriptor(descriptor),
      m_exposedIndex(exposedIndex) {
    if (m_source) m_source->AddRef();
    if (m_descriptor) m_descriptor->AddRef();
}
HRESULT STDMETHODCALLTYPE CMediaStream::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
        IsEqualGUID(riid, IID_IMFMediaStream)) {
        *ppv = static_cast<IMFMediaStream*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CMediaStream::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CMediaStream::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
HRESULT STDMETHODCALLTYPE CMediaStream::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
    return m_queue->GetEvent(dwFlags, ppEvent);
}
HRESULT STDMETHODCALLTYPE CMediaStream::BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) {
    return m_queue->BeginGetEvent(pCallback, punkState);
}
HRESULT STDMETHODCALLTYPE CMediaStream::EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) {
    return m_queue->EndGetEvent(pResult, ppEvent);
}
HRESULT STDMETHODCALLTYPE CMediaStream::QueueEvent(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, const PROPVARIANT* pvValue) {
    return m_queue->QueueEventParams(met, guidExtendedType, hrStatus, pvValue);
}
HRESULT STDMETHODCALLTYPE CMediaStream::GetMediaSource(IMFMediaSource** ppMediaSource) {
    if (!ppMediaSource) return E_POINTER;
    *ppMediaSource = m_source.Get();
    if (*ppMediaSource) (*ppMediaSource)->AddRef();
    return *ppMediaSource ? S_OK : MF_E_SHUTDOWN;
}
HRESULT STDMETHODCALLTYPE CMediaStream::GetStreamDescriptor(IMFStreamDescriptor** ppStreamDescriptor) {
    if (!ppStreamDescriptor) return E_POINTER;
    *ppStreamDescriptor = m_descriptor.Get();
    if (*ppStreamDescriptor) (*ppStreamDescriptor)->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaStream::RequestSample(IUnknown* pToken) {
    if (!m_source) return MF_E_SHUTDOWN;
    std::lock_guard<std::mutex> lock_(m_source->m_lock);
    if (m_source->m_state == CMediaSource::State::Shutdown) return MF_E_SHUTDOWN;
    if (m_source->m_state != CMediaSource::State::Started)
        return MF_E_INVALIDREQUEST;
    if (pToken) {
        ComPtr<IUnknown> held(pToken); held->AddRef();
        m_tokens.push_back(held);
    } else {
        m_tokens.push_back(ComPtr<IUnknown>());
    }
    return m_source->DeliverLocked(this);
}

CMediaSource::CMediaSource(std::shared_ptr<ShimDemux> demux)
    : m_demux(std::move(demux)), m_queue(new CEventQueue()) {}
CMediaSource::~CMediaSource() = default;

HRESULT CMediaSource::Init() {
    std::vector<ComPtr<IMFStreamDescriptor>> descriptors;
    std::vector<bool> selected;
    for (size_t i = 0; i < m_demux->streams.size(); i++) {
        const ShimStreamInfo& info = m_demux->streams[i];
        std::vector<ComPtr<IMFMediaType>> types;
        ComPtr<IMFMediaType> clone;
        CloneMediaType(info.nativeType.Get(), clone.ReleaseAndGetAddressOf());
        types.push_back(clone);
        ComPtr<CStreamDescriptor> sd(
            new CStreamDescriptor((DWORD)info.avIndex, std::move(types)));
        // Default selection: first video + first audio stream.
        bool sel = true;
        for (size_t j = 0; j < i; j++) {
            if (m_demux->streams[j].video == info.video) { sel = false; break; }
        }
        ComPtr<CMediaStream> stream(new CMediaStream(this, (int)i, sd.Get()));
        stream->m_selected = sel;
        m_streams.push_back(stream);
        ComPtr<IMFStreamDescriptor> sdIface(sd.Get()); sdIface->AddRef();
        descriptors.push_back(sdIface);
        selected.push_back(sel);
    }
    m_presentation = ComPtr<CPresentationDescriptor>(
        new CPresentationDescriptor(descriptors, selected));
    if (m_demux->duration100ns >= 0)
        m_presentation->SetUINT64(MF_PD_DURATION, (UINT64)m_demux->duration100ns);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CMediaSource::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) ||
        IsEqualGUID(riid, IID_IMFMediaEventGenerator) ||
        IsEqualGUID(riid, IID_IMFMediaSource)) {
        *ppv = static_cast<IMFMediaSource*>(this); AddRef(); return S_OK;
    }
    if (IsEqualGUID(riid, IID_IShimDemuxAccess)) {
        *ppv = static_cast<IShimDemuxAccess*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CMediaSource::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CMediaSource::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
HRESULT STDMETHODCALLTYPE CMediaSource::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
    return m_queue->GetEvent(dwFlags, ppEvent);
}
HRESULT STDMETHODCALLTYPE CMediaSource::BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) {
    return m_queue->BeginGetEvent(pCallback, punkState);
}
HRESULT STDMETHODCALLTYPE CMediaSource::EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) {
    return m_queue->EndGetEvent(pResult, ppEvent);
}
HRESULT STDMETHODCALLTYPE CMediaSource::QueueEvent(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, const PROPVARIANT* pvValue) {
    return m_queue->QueueEventParams(met, guidExtendedType, hrStatus, pvValue);
}
HRESULT STDMETHODCALLTYPE CMediaSource::GetCharacteristics(DWORD* pdwCharacteristics) {
    if (!pdwCharacteristics) return E_POINTER;
    DWORD caps = MFMEDIASOURCE_CAN_PAUSE;
    if (m_demux && m_demux->seekable) caps |= MFMEDIASOURCE_CAN_SEEK;
    if (m_demux && m_demux->duration100ns < 0) caps |= MFMEDIASOURCE_IS_LIVE;
    *pdwCharacteristics = caps;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaSource::CreatePresentationDescriptor(IMFPresentationDescriptor** ppPresentationDescriptor) {
    if (!ppPresentationDescriptor) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
    return m_presentation->Clone(ppPresentationDescriptor);
}

HRESULT CMediaSource::DeliverLocked(CMediaStream* stream) {
    // m_lock held by caller.
    std::lock_guard<std::mutex> demuxLock(m_demux->lock);
    const ShimStreamInfo& info = m_demux->streams[stream->m_exposedIndex];
    std::vector<bool> selectedByAv;
    if (m_demux->fmt) selectedByAv.assign(m_demux->fmt->nb_streams, false);
    for (auto& s : m_streams) {
        int av = m_demux->streams[s->m_exposedIndex].avIndex;
        if (av < (int)selectedByAv.size()) selectedByAv[av] = s->m_selected;
    }
    while (!stream->m_tokens.empty()) {
        ComPtr<IUnknown> token = stream->m_tokens.front();
        stream->m_tokens.pop_front();
        AVPacket* pkt = m_demux->NextPacketLocked(info.avIndex, &selectedByAv);
        if (!pkt) {
            if (!stream->m_eosSent) {
                stream->m_eosSent = true;
                stream->m_queue->QueueEventParams(MEEndOfStream, GUID_NULL, S_OK, nullptr);
                CheckEndOfPresentationLocked();
            }
            return S_OK;
        }
        ComPtr<IMFSample> sample;
        AVStream* avStream = m_demux->fmt->streams[info.avIndex];
        HRESULT hr = MakeSampleFromPacket(pkt, avStream->time_base,
                                          sample.ReleaseAndGetAddressOf());
        av_packet_free(&pkt);
        if (FAILED(hr)) return hr;
        if (token) sample->SetUnknown(MFSampleExtension_Token, token.Get());
        PROPVARIANT pv; PropVariantInit(&pv);
        pv.vt = VT_UNKNOWN; pv.punkVal = sample.Get();
        stream->m_queue->QueueEventParams(MEMediaSample, GUID_NULL, S_OK, &pv);
    }
    return S_OK;
}

void CMediaSource::CheckEndOfPresentationLocked() {
    for (auto& s : m_streams)
        if (s->m_selected && !s->m_eosSent) return;
    m_queue->QueueEventParams(MEEndOfPresentation, GUID_NULL, S_OK, nullptr);
}

HRESULT STDMETHODCALLTYPE CMediaSource::Start(IMFPresentationDescriptor* pPresentationDescriptor,
                                              const GUID* pguidTimeFormat,
                                              const PROPVARIANT* pvarStartPosition) {
    if (!pPresentationDescriptor) return E_POINTER;
    if (pguidTimeFormat && !IsEqualGUID(*pguidTimeFormat, GUID_NULL))
        return MF_E_UNSUPPORTED_TIME_FORMAT;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;

    DWORD count = 0;
    pPresentationDescriptor->GetStreamDescriptorCount(&count);
    if (count != m_streams.size()) return E_INVALIDARG;
    bool anyNew = false;
    for (DWORD i = 0; i < count; i++) {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        HRESULT hr = pPresentationDescriptor->GetStreamDescriptorByIndex(
            i, &selected, sd.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        bool was = m_streams[i]->m_selected;
        m_streams[i]->m_selected = selected != FALSE;
        if (selected && !was) anyNew = true;
        if (selected) m_streams[i]->m_eosSent = false;
    }

    int64_t startPos = 0;
    bool hasStartPos = false;
    if (pvarStartPosition && pvarStartPosition->vt == VT_I8) {
        startPos = pvarStartPosition->hVal.QuadPart;
        hasStartPos = true;
    }
    if (hasStartPos || !m_startedOnce) {
        std::lock_guard<std::mutex> demuxLock(m_demux->lock);
        if (hasStartPos && startPos > 0) m_demux->SeekLocked(startPos);
        else if (!m_startedOnce && hasStartPos && startPos == 0) { /* at start */ }
    }
    m_startedOnce = true;
    m_state = State::Started;

    // MENewStream for newly selected streams, then started events.
    for (auto& s : m_streams) {
        if (s->m_selected && anyNew) {
            PROPVARIANT pv; PropVariantInit(&pv);
            pv.vt = VT_UNKNOWN; pv.punkVal = s.Get();
            m_queue->QueueEventParams(MENewStream, GUID_NULL, S_OK, &pv);
        }
    }
    PROPVARIANT pv; PropVariantInit(&pv);
    pv.vt = VT_I8; pv.hVal.QuadPart = startPos;
    m_queue->QueueEventParams(MESourceStarted, GUID_NULL, S_OK, &pv);
    for (auto& s : m_streams) {
        if (!s->m_selected) continue;
        PROPVARIANT spv; PropVariantInit(&spv);
        spv.vt = VT_I8; spv.hVal.QuadPart = startPos;
        s->m_queue->QueueEventParams(MEStreamStarted, GUID_NULL, S_OK, &spv);
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaSource::Stop() {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
    m_state = State::Stopped;
    for (auto& s : m_streams) s->m_tokens.clear();
    m_queue->QueueEventParams(MESourceStopped, GUID_NULL, S_OK, nullptr);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaSource::Pause() {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
    if (m_state != State::Started) return MF_E_INVALID_STATE_TRANSITION;
    m_state = State::Paused;
    m_queue->QueueEventParams(MESourcePaused, GUID_NULL, S_OK, nullptr);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CMediaSource::Shutdown() {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_state == State::Shutdown) return MF_E_SHUTDOWN;
    m_state = State::Shutdown;
    for (auto& s : m_streams) {
        s->m_tokens.clear();
        s->m_queue->Shutdown();
        s->m_source.Reset(); // break stream->source cycle
    }
    m_queue->Shutdown();
    if (m_demux) {
        std::lock_guard<std::mutex> demuxLock(m_demux->lock);
        m_demux->CloseLocked();
    }
    return S_OK;
}

HRESULT CreateMediaSource(std::shared_ptr<ShimDemux> demux, IMFMediaSource** ppSource) {
    if (!ppSource) return E_POINTER;
    *ppSource = nullptr;
    if (!demux) return E_INVALIDARG;
    ComPtr<CMediaSource> source(new CMediaSource(std::move(demux)));
    HRESULT hr = source->Init();
    if (FAILED(hr)) return hr;
    *ppSource = source.Detach();
    return S_OK;
}

// ============================================================================
// CSourceResolver
// ============================================================================
SHIM_IUNKNOWN_IMPL(CSourceResolver, IMFSourceResolver)

HRESULT STDMETHODCALLTYPE CSourceResolver::CreateObjectFromURL(LPCWSTR pwszURL, DWORD dwFlags, IPropertyStore* /*pProps*/, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) {
    if (!pwszURL || !ppObject) return E_POINTER;
    *ppObject = nullptr;
    if (dwFlags & MF_RESOLUTION_MEDIASOURCE) { /* what we create */ }
    std::shared_ptr<ShimDemux> demux;
    HRESULT hr = OpenDemuxFromUrl(pwszURL, demux);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaSource> source;
    hr = CreateMediaSource(demux, source.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    if (pObjectType) *pObjectType = MF_OBJECT_MEDIASOURCE;
    *ppObject = source.Detach();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSourceResolver::CreateObjectFromByteStream(IMFByteStream* pByteStream, LPCWSTR pwszURL, DWORD /*dwFlags*/, IPropertyStore* /*pProps*/, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) {
    if (!pByteStream || !ppObject) return E_POINTER;
    *ppObject = nullptr;
    std::shared_ptr<ShimDemux> demux;
    HRESULT hr = OpenDemuxFromByteStream(pByteStream, pwszURL, demux);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaSource> source;
    hr = CreateMediaSource(demux, source.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    if (pObjectType) *pObjectType = MF_OBJECT_MEDIASOURCE;
    *ppObject = source.Detach();
    return S_OK;
}
namespace {
void BeginCreateAsync(bool fromUrl, std::wstring url, ComPtr<IMFByteStream> byteStream,
                      IMFAsyncCallback* callback, IUnknown* state) {
    ComPtr<CAsyncResult> result(new CAsyncResult(nullptr, callback, state));
    std::thread([fromUrl, url, byteStream, result]() mutable {
        std::shared_ptr<ShimDemux> demux;
        HRESULT hr = fromUrl ? OpenDemuxFromUrl(url.c_str(), demux)
                             : OpenDemuxFromByteStream(byteStream.Get(), url.c_str(), demux);
        ComPtr<IMFMediaSource> source;
        if (SUCCEEDED(hr)) hr = CreateMediaSource(demux, source.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) {
            // Stash the created source as the result object.
            ComPtr<CAsyncResult> withObject(
                new CAsyncResult(source.Get(), result->Callback(),
                                 result->GetStateNoAddRef()));
            withObject->objectType = MF_OBJECT_MEDIASOURCE;
            withObject->SetStatus(S_OK);
            IMFAsyncCallback* cb = withObject->Callback();
            if (cb) cb->Invoke(withObject.Get());
            return;
        }
        result->SetStatus(hr);
        IMFAsyncCallback* cb = result->Callback();
        if (cb) cb->Invoke(result.Get());
    }).detach();
}
HRESULT EndCreateCommon(IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) {
    if (!pResult || !ppObject) return E_POINTER;
    *ppObject = nullptr;
    HRESULT hr = pResult->GetStatus();
    if (FAILED(hr)) return hr;
    hr = pResult->GetObject(ppObject);
    if (FAILED(hr) || !*ppObject) return MF_E_INVALIDREQUEST;
    if (pObjectType) *pObjectType = MF_OBJECT_MEDIASOURCE;
    return S_OK;
}
} // namespace
HRESULT STDMETHODCALLTYPE CSourceResolver::BeginCreateObjectFromURL(LPCWSTR pwszURL, DWORD /*dwFlags*/, IPropertyStore* /*pProps*/, IUnknown** ppIUnknownCancelCookie, IMFAsyncCallback* pCallback, IUnknown* punkState) {
    if (!pwszURL || !pCallback) return E_POINTER;
    if (ppIUnknownCancelCookie) *ppIUnknownCancelCookie = nullptr;
    BeginCreateAsync(true, pwszURL, ComPtr<IMFByteStream>(), pCallback, punkState);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSourceResolver::EndCreateObjectFromURL(IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) {
    return EndCreateCommon(pResult, pObjectType, ppObject);
}
HRESULT STDMETHODCALLTYPE CSourceResolver::BeginCreateObjectFromByteStream(IMFByteStream* pByteStream, LPCWSTR pwszURL, DWORD /*dwFlags*/, IPropertyStore* /*pProps*/, IUnknown** ppIUnknownCancelCookie, IMFAsyncCallback* pCallback, IUnknown* punkState) {
    if (!pByteStream || !pCallback) return E_POINTER;
    if (ppIUnknownCancelCookie) *ppIUnknownCancelCookie = nullptr;
    ComPtr<IMFByteStream> held(pByteStream); held->AddRef();
    BeginCreateAsync(false, pwszURL ? pwszURL : L"", held, pCallback, punkState);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSourceResolver::EndCreateObjectFromByteStream(IMFAsyncResult* pResult, MF_OBJECT_TYPE* pObjectType, IUnknown** ppObject) {
    return EndCreateCommon(pResult, pObjectType, ppObject);
}
HRESULT STDMETHODCALLTYPE CSourceResolver::CancelObjectCreation(IUnknown* /*pIUnknownCancelCookie*/) {
    return S_OK; // creation runs to completion on its worker; nothing to cancel
}

// ============================================================================
// CSourceReader
// Passthrough (compressed) by default; SetCurrentMediaType to NV12/RGB32
// (video) or PCM/Float (audio) switches that stream to FFmpeg decode +
// swscale/swresample. Other conversions return MF_E_INVALIDMEDIATYPE.
// ============================================================================
CSourceReader::StreamState::~StreamState() { CloseDecoder(); }
void CSourceReader::StreamState::CloseDecoder() {
    if (sws) { sws_freeContext(sws); sws = nullptr; }
    if (swr) { swr_free(&swr); }
    if (dec) avcodec_free_context(&dec);
    decodedQueue.clear();
    decoderFlushed = false;
}
CSourceReader::~CSourceReader() = default;
SHIM_IUNKNOWN_IMPL(CSourceReader, IMFSourceReader)

HRESULT CSourceReader::CreateFromDemux(std::shared_ptr<ShimDemux> demux, IMFSourceReader** ppReader) {
    if (!ppReader) return E_POINTER;
    *ppReader = nullptr;
    if (!demux) return E_INVALIDARG;
    ComPtr<CSourceReader> reader(new CSourceReader());
    reader->m_demux = std::move(demux);
    HRESULT hr = reader->InitFromDemux();
    if (FAILED(hr)) return hr;
    *ppReader = reader.Detach();
    return S_OK;
}
HRESULT CSourceReader::CreateFromMediaSource(IMFMediaSource* source, IMFSourceReader** ppReader) {
    if (!source || !ppReader) return E_POINTER;
    *ppReader = nullptr;
    ComPtr<CSourceReader> reader(new CSourceReader());
    // Shim source: adopt its demux directly (no re-open, no event dance).
    // The reader's shared_ptr keeps the demux alive independently of the
    // source object; the source reference is deliberately not kept.
    ComPtr<IShimDemuxAccess> access;
    if (SUCCEEDED(source->QueryInterface(IID_IShimDemuxAccess,
                                         (void**)access.ReleaseAndGetAddressOf())) &&
        access && access->GetDemuxSlot() && *access->GetDemuxSlot()) {
        reader->m_demux = *access->GetDemuxSlot();
        HRESULT hr = reader->InitFromDemux();
        if (FAILED(hr)) return hr;
        *ppReader = reader.Detach();
        return S_OK;
    }
    reader->m_source = ComPtr<IMFMediaSource>(source);
    reader->m_source->AddRef();
    HRESULT hr = reader->InitFromForeignSource(source);
    if (FAILED(hr)) return hr;
    *ppReader = reader.Detach();
    return S_OK;
}

HRESULT CSourceReader::InitFromDemux() {
    m_streams.clear();
    m_pending.clear();
    for (const auto& info : m_demux->streams) {
        auto st = std::make_unique<StreamState>();
        st->info = info;
        st->video = info.video;
        st->selected = true;
        CloneMediaType(info.nativeType.Get(), st->nativeType.ReleaseAndGetAddressOf());
        m_streams.push_back(std::move(st));
        m_pending.emplace_back();
    }
    return m_streams.empty() ? MF_E_INVALIDMEDIATYPE : S_OK;
}

HRESULT CSourceReader::InitFromForeignSource(IMFMediaSource* source) {
    ComPtr<IMFPresentationDescriptor> pd;
    HRESULT hr = source->CreatePresentationDescriptor(pd.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    DWORD count = 0;
    pd->GetStreamDescriptorCount(&count);
    if (count == 0) return MF_E_INVALIDMEDIATYPE;
    m_foreignPd = pd;
    m_streams.clear();
    m_pending.clear();
    m_foreignStreams.assign(count, ComPtr<IMFMediaStream>());
    for (DWORD i = 0; i < count; i++) {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        hr = pd->GetStreamDescriptorByIndex(i, &selected, sd.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        pd->SelectStream(i);
        ComPtr<IMFMediaTypeHandler> handler;
        hr = sd->GetMediaTypeHandler(handler.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return hr;
        auto st = std::make_unique<StreamState>();
        hr = handler->GetCurrentMediaType(st->nativeType.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            hr = handler->GetMediaTypeByIndex(0, st->nativeType.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return hr;
        }
        GUID major = GUID_NULL;
        st->nativeType->GetGUID(MF_MT_MAJOR_TYPE, &major);
        st->video = IsEqualGUID(major, MFMediaType_Video) != FALSE;
        st->selected = true;
        m_streams.push_back(std::move(st));
        m_pending.emplace_back();
    }
    // Start the source and collect MENewStream events to learn the
    // IMFMediaStream objects (matched to descriptors by stream identifier).
    PROPVARIANT start; PropVariantInit(&start);
    start.vt = VT_I8; start.hVal.QuadPart = 0;
    hr = source->Start(pd.Get(), nullptr, &start);
    if (FAILED(hr)) return hr;
    DWORD matched = 0;
    for (int attempt = 0; attempt < 200 && matched < count; attempt++) {
        ComPtr<IMFMediaEvent> event;
        hr = source->GetEvent(MF_EVENT_FLAG_NO_WAIT, event.ReleaseAndGetAddressOf());
        if (FAILED(hr)) { Sleep(5); continue; }
        MediaEventType type = MEUnknown;
        event->GetType(&type);
        if (type == MENewStream || type == MEUpdatedStream) {
            PROPVARIANT pv; PropVariantInit(&pv);
            if (SUCCEEDED(event->GetValue(&pv)) && pv.vt == VT_UNKNOWN && pv.punkVal) {
                ComPtr<IMFMediaStream> stream;
                if (SUCCEEDED(pv.punkVal->QueryInterface(
                        IID_IMFMediaStream, (void**)stream.ReleaseAndGetAddressOf()))) {
                    ComPtr<IMFStreamDescriptor> sd;
                    DWORD streamId = 0;
                    if (SUCCEEDED(stream->GetStreamDescriptor(sd.ReleaseAndGetAddressOf())) &&
                        SUCCEEDED(sd->GetStreamIdentifier(&streamId))) {
                        for (DWORD i = 0; i < count; i++) {
                            BOOL sel = FALSE;
                            ComPtr<IMFStreamDescriptor> want;
                            pd->GetStreamDescriptorByIndex(i, &sel, want.ReleaseAndGetAddressOf());
                            DWORD wantId = 0;
                            want->GetStreamIdentifier(&wantId);
                            if (wantId == streamId && !m_foreignStreams[i]) {
                                m_foreignStreams[i] = stream;
                                matched++;
                                break;
                            }
                        }
                    }
                }
            }
            PropVariantClear(&pv);
        }
    }
    if (matched == 0) return MF_E_INVALIDREQUEST;
    return S_OK;
}

int CSourceReader::ResolveStreamIndex(DWORD index, bool forRead) {
    if (index == MF_SOURCE_READER_ANY_STREAM) return forRead ? -2 : -1;
    if (index == MF_SOURCE_READER_FIRST_VIDEO_STREAM ||
        index == MF_SOURCE_READER_FIRST_AUDIO_STREAM) {
        bool wantVideo = index == MF_SOURCE_READER_FIRST_VIDEO_STREAM;
        for (size_t i = 0; i < m_streams.size(); i++)
            if (m_streams[i]->video == wantVideo) return (int)i;
        return -1;
    }
    if (index < m_streams.size()) return (int)index;
    return -1;
}

HRESULT STDMETHODCALLTYPE CSourceReader::GetStreamSelection(DWORD index, BOOL* selected) {
    if (!selected) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index == MF_SOURCE_READER_ANY_STREAM) {
        *selected = FALSE;
        for (auto& st : m_streams) if (st->selected) { *selected = TRUE; break; }
        return S_OK;
    }
    int i = ResolveStreamIndex(index, false);
    if (i < 0) return MF_E_INVALIDSTREAMNUMBER;
    *selected = m_streams[i]->selected ? TRUE : FALSE;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSourceReader::SetStreamSelection(DWORD index, BOOL selected) {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index == MF_SOURCE_READER_ANY_STREAM) {
        for (auto& st : m_streams) st->selected = selected != FALSE;
        return S_OK;
    }
    int i = ResolveStreamIndex(index, false);
    if (i < 0) return MF_E_INVALIDSTREAMNUMBER;
    m_streams[i]->selected = selected != FALSE;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSourceReader::GetNativeMediaType(DWORD index, DWORD typeindex, IMFMediaType** type) {
    if (!type) return E_POINTER;
    *type = nullptr;
    std::lock_guard<std::mutex> lock_(m_lock);
    int i = ResolveStreamIndex(index, false);
    if (i < 0) return MF_E_INVALIDSTREAMNUMBER;
    if (typeindex == MF_SOURCE_READER_CURRENT_TYPE_INDEX)
        return CloneMediaType(m_streams[i]->currentType
                                  ? m_streams[i]->currentType.Get()
                                  : m_streams[i]->nativeType.Get(), type);
    if (typeindex != 0) return MF_E_NO_MORE_TYPES;
    return CloneMediaType(m_streams[i]->nativeType.Get(), type);
}
HRESULT STDMETHODCALLTYPE CSourceReader::GetCurrentMediaType(DWORD index, IMFMediaType** type) {
    if (!type) return E_POINTER;
    *type = nullptr;
    std::lock_guard<std::mutex> lock_(m_lock);
    int i = ResolveStreamIndex(index, false);
    if (i < 0) return MF_E_INVALIDSTREAMNUMBER;
    return CloneMediaType(m_streams[i]->currentType
                              ? m_streams[i]->currentType.Get()
                              : m_streams[i]->nativeType.Get(), type);
}
HRESULT STDMETHODCALLTYPE CSourceReader::SetCurrentMediaType(DWORD index, DWORD* /*reserved*/, IMFMediaType* type) {
    std::lock_guard<std::mutex> lock_(m_lock);
    int i = ResolveStreamIndex(index, false);
    if (i < 0) return MF_E_INVALIDSTREAMNUMBER;
    StreamState& st = *m_streams[i];
    if (!type) { // reset to native passthrough
        st.currentType.Reset();
        st.decode = false;
        st.CloseDecoder();
        return S_OK;
    }
    GUID major = GUID_NULL, subtype = GUID_NULL, nativeMajor = GUID_NULL, nativeSubtype = GUID_NULL;
    if (FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major)) ||
        FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)))
        return MF_E_INVALIDMEDIATYPE;
    st.nativeType->GetGUID(MF_MT_MAJOR_TYPE, &nativeMajor);
    st.nativeType->GetGUID(MF_MT_SUBTYPE, &nativeSubtype);
    if (!IsEqualGUID(major, nativeMajor)) return MF_E_INVALIDMEDIATYPE;
    bool decode = false;
    if (IsEqualGUID(subtype, nativeSubtype)) {
        decode = false;
    } else if (st.video && (IsEqualGUID(subtype, MFVideoFormat_NV12) ||
                            IsEqualGUID(subtype, MFVideoFormat_RGB32))) {
        decode = true;
    } else if (!st.video && (IsEqualGUID(subtype, MFAudioFormat_PCM) ||
                             IsEqualGUID(subtype, MFAudioFormat_Float))) {
        decode = true;
    } else {
        return MF_E_INVALIDMEDIATYPE;
    }
    ComPtr<IMFMediaType> clone;
    HRESULT hr = CloneMediaType(type, clone.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    st.currentType = clone;
    st.decode = decode;
    st.CloseDecoder(); // reopened lazily with the new output format
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSourceReader::SetCurrentPosition(REFGUID format, REFPROPVARIANT position) {
    if (!IsEqualGUID(format, GUID_NULL)) return MF_E_UNSUPPORTED_TIME_FORMAT;
    if (position.vt != VT_I8) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock_(m_lock);
    int64_t pos = position.hVal.QuadPart;
    for (auto& q : m_pending) q.clear();
    for (auto& st : m_streams) {
        st->decodedQueue.clear();
        st->decoderFlushed = false;
        st->foreignEos = false;
        st->foreignRequested = false;
        if (st->dec) avcodec_flush_buffers(st->dec);
    }
    m_eof = false;
    if (m_demux) {
        std::lock_guard<std::mutex> demuxLock(m_demux->lock);
        return m_demux->SeekLocked(pos);
    }
    if (m_source && m_foreignPd) {
        PROPVARIANT start; PropVariantInit(&start);
        start.vt = VT_I8; start.hVal.QuadPart = pos;
        return m_source->Start(m_foreignPd.Get(), nullptr, &start);
    }
    return MF_E_INVALIDREQUEST;
}
HRESULT STDMETHODCALLTYPE CSourceReader::Flush(DWORD index) {
    std::lock_guard<std::mutex> lock_(m_lock);
    auto flushOne = [&](int i) {
        m_pending[i].clear();
        m_streams[i]->decodedQueue.clear();
        m_streams[i]->decoderFlushed = false;
        m_streams[i]->foreignRequested = false;
        if (m_streams[i]->dec) avcodec_flush_buffers(m_streams[i]->dec);
    };
    if (index == MF_SOURCE_READER_ANY_STREAM) {
        for (size_t i = 0; i < m_streams.size(); i++) flushOne((int)i);
        return S_OK;
    }
    int i = ResolveStreamIndex(index, false);
    if (i < 0) return MF_E_INVALIDSTREAMNUMBER;
    flushOne(i);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSourceReader::GetServiceForStream(DWORD, REFGUID, REFIID, void** object) {
    if (object) *object = nullptr;
    return E_NOTIMPL;
}
HRESULT STDMETHODCALLTYPE CSourceReader::GetPresentationAttribute(DWORD index, REFGUID guid, PROPVARIANT* attr) {
    if (!attr) return E_POINTER;
    PropVariantInit(attr);
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index != MF_SOURCE_READER_MEDIASOURCE &&
        ResolveStreamIndex(index, false) < 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (IsEqualGUID(guid, MF_PD_DURATION)) {
        int64_t duration = -1;
        if (m_demux) duration = m_demux->duration100ns;
        else if (m_foreignPd) {
            UINT64 v = 0;
            if (SUCCEEDED(m_foreignPd->GetUINT64(MF_PD_DURATION, &v))) duration = (int64_t)v;
        }
        if (duration < 0) return MF_E_ATTRIBUTENOTFOUND;
        attr->vt = VT_UI8;
        attr->uhVal.QuadPart = (UINT64)duration;
        return S_OK;
    }
    return MF_E_ATTRIBUTENOTFOUND;
}

HRESULT CSourceReader::PumpOnePacket(int wantExposedIndex) {
    if (m_demux) {
        std::lock_guard<std::mutex> demuxLock(m_demux->lock);
        std::vector<bool> selectedByAv;
        if (m_demux->fmt) selectedByAv.assign(m_demux->fmt->nb_streams, false);
        for (size_t i = 0; i < m_streams.size(); i++) {
            int av = m_demux->streams[i].avIndex;
            if (av < (int)selectedByAv.size())
                selectedByAv[av] = m_streams[i]->selected ||
                                   (int)i == wantExposedIndex;
        }
        int wantAv = wantExposedIndex >= 0
                         ? m_demux->streams[wantExposedIndex].avIndex : -1;
        AVPacket* pkt = m_demux->NextPacketLocked(wantAv, &selectedByAv);
        if (!pkt) { m_eof = true; return S_FALSE; }
        int exposed = m_demux->ExposedIndexForAvIndex(pkt->stream_index);
        PendingPacket pending;
        pending.exposedIndex = exposed;
        pending.data.assign(pkt->data, pkt->data + pkt->size);
        AVRational tb = m_demux->fmt->streams[pkt->stream_index]->time_base;
        int64_t pts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
        pending.time100ns = RescaleTo100ns(pts, tb);
        pending.duration100ns = pkt->duration > 0 ? RescaleTo100ns(pkt->duration, tb) : 0;
        pending.keyframe = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
        av_packet_free(&pkt);
        if (exposed >= 0) m_pending[exposed].push_back(std::move(pending));
        return S_OK;
    }
    // Foreign IMFMediaSource: request + poll stream events.
    bool anyAlive = false;
    for (size_t i = 0; i < m_streams.size(); i++) {
        if (!m_foreignStreams[i] || m_streams[i]->foreignEos) continue;
        if (!m_streams[i]->selected && (int)i != wantExposedIndex) continue;
        anyAlive = true;
        if (!m_streams[i]->foreignRequested && m_pending[i].empty()) {
            if (SUCCEEDED(m_foreignStreams[i]->RequestSample(nullptr)))
                m_streams[i]->foreignRequested = true;
        }
    }
    if (!anyAlive) { m_eof = true; return S_FALSE; }
    for (int attempt = 0; attempt < 500; attempt++) {
        bool got = false;
        for (size_t i = 0; i < m_streams.size(); i++) {
            if (!m_foreignStreams[i]) continue;
            ComPtr<IMFMediaEvent> event;
            while (SUCCEEDED(m_foreignStreams[i]->GetEvent(
                       MF_EVENT_FLAG_NO_WAIT, event.ReleaseAndGetAddressOf()))) {
                MediaEventType type = MEUnknown;
                event->GetType(&type);
                if (type == MEMediaSample) {
                    PROPVARIANT pv; PropVariantInit(&pv);
                    if (SUCCEEDED(event->GetValue(&pv)) && pv.vt == VT_UNKNOWN && pv.punkVal) {
                        ComPtr<IMFSample> sample;
                        if (SUCCEEDED(pv.punkVal->QueryInterface(
                                IID_IMFSample, (void**)sample.ReleaseAndGetAddressOf()))) {
                            PendingPacket pending;
                            pending.exposedIndex = (int)i;
                            DWORD total = 0;
                            sample->GetTotalLength(&total);
                            pending.data.resize(total);
                            ComPtr<IMFMediaBuffer> buffer;
                            if (total && SUCCEEDED(sample->ConvertToContiguousBuffer(
                                             buffer.ReleaseAndGetAddressOf()))) {
                                BYTE* src = nullptr; DWORD maxLen = 0, curLen = 0;
                                if (SUCCEEDED(buffer->Lock(&src, &maxLen, &curLen))) {
                                    memcpy(pending.data.data(), src,
                                           std::min<DWORD>(curLen, total));
                                    buffer->Unlock();
                                }
                            }
                            LONGLONG t = 0, d = 0;
                            if (SUCCEEDED(sample->GetSampleTime(&t))) pending.time100ns = t;
                            if (SUCCEEDED(sample->GetSampleDuration(&d))) pending.duration100ns = d;
                            UINT32 clean = 0;
                            pending.keyframe =
                                SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) &&
                                clean != 0;
                            m_pending[i].push_back(std::move(pending));
                            got = true;
                        }
                    }
                    PropVariantClear(&pv);
                    m_streams[i]->foreignRequested = false;
                } else if (type == MEEndOfStream) {
                    m_streams[i]->foreignEos = true;
                    m_streams[i]->foreignRequested = false;
                }
                event.Reset();
            }
        }
        if (got) return S_OK;
        bool allEos = true;
        for (size_t i = 0; i < m_streams.size(); i++) {
            if (!m_foreignStreams[i]) continue;
            if (!m_streams[i]->selected && (int)i != wantExposedIndex) continue;
            if (!m_streams[i]->foreignEos) allEos = false;
        }
        if (allEos) { m_eof = true; return S_FALSE; }
        Sleep(2);
    }
    return MF_E_INVALIDREQUEST; // foreign source produced nothing in ~1s
}

HRESULT CSourceReader::OpenDecoder(StreamState& st) {
    if (st.dec) return S_OK;
    GUID nativeSubtype = GUID_NULL;
    st.nativeType->GetGUID(MF_MT_SUBTYPE, &nativeSubtype);
    bool isVideo = false;
    AVCodecID codecId = CodecIdForSubtype(nativeSubtype, &isVideo);
    if (codecId == AV_CODEC_ID_NONE) return MF_E_INVALIDMEDIATYPE;
    const AVCodec* codec = avcodec_find_decoder(codecId);
    if (!codec) return MF_E_INVALIDMEDIATYPE;
    st.dec = avcodec_alloc_context3(codec);
    if (!st.dec) return E_OUTOFMEMORY;
    st.dec->pkt_timebase = AVRational{1, 10000000};
    UINT64 frameSize = 0;
    if (SUCCEEDED(st.nativeType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize))) {
        st.dec->width = (int)(frameSize >> 32);
        st.dec->height = (int)(frameSize & 0xFFFFFFFF);
    }
    UINT32 v = 0;
    if (SUCCEEDED(st.nativeType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)))
        st.dec->sample_rate = (int)v;
    if (SUCCEEDED(st.nativeType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0) {
        av_channel_layout_default(&st.dec->ch_layout, (int)v);
    }
    UINT32 extraSize = 0;
    if (SUCCEEDED(st.nativeType->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &extraSize)) &&
        extraSize > 0 && extraSize < 1024 * 1024) {
        st.dec->extradata = (uint8_t*)av_mallocz(extraSize + AV_INPUT_BUFFER_PADDING_SIZE);
        if (st.dec->extradata) {
            if (SUCCEEDED(st.nativeType->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER,
                                                 st.dec->extradata, extraSize, &extraSize)))
                st.dec->extradata_size = (int)extraSize;
            else
                av_freep(&st.dec->extradata);
        }
    }
    st.dec->thread_count = 0;
    if (avcodec_open2(st.dec, codec, nullptr) < 0) {
        st.CloseDecoder();
        return MF_E_INVALIDMEDIATYPE;
    }
    return S_OK;
}

HRESULT CSourceReader::MakeDecodedSample(StreamState& st, AVFrame* frame, IMFSample** ppSample) {
    *ppSample = nullptr;
    GUID outSubtype = GUID_NULL;
    st.currentType->GetGUID(MF_MT_SUBTYPE, &outSubtype);
    ComPtr<CSample> sample(new CSample());
    int64_t pts = frame->best_effort_timestamp;
    sample->SetSampleTime(pts == AV_NOPTS_VALUE ? 0 : pts); // already 100ns units
    if (st.video) {
        int outW = frame->width, outH = frame->height;
        UINT64 frameSize = 0;
        if (SUCCEEDED(st.currentType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)) &&
            (frameSize >> 32) > 0 && (frameSize & 0xFFFFFFFF) > 0) {
            outW = (int)(frameSize >> 32);
            outH = (int)(frameSize & 0xFFFFFFFF);
        }
        bool rgb32 = IsEqualGUID(outSubtype, MFVideoFormat_RGB32) != FALSE;
        AVPixelFormat outFmt = rgb32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
        DWORD size = rgb32 ? (DWORD)outW * outH * 4
                           : (DWORD)outW * outH * 3 / 2;
        ComPtr<CBuffer> buffer(new CBuffer(size));
        BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
        buffer->Lock(&dest, &maxLen, &curLen);
        uint8_t* planes[4] = { dest, dest + (size_t)outW * outH, nullptr, nullptr };
        int strides[4] = { rgb32 ? outW * 4 : outW, outW, 0, 0 };
        st.sws = sws_getCachedContext(st.sws, frame->width, frame->height,
                                      (AVPixelFormat)frame->format, outW, outH,
                                      outFmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!st.sws) { buffer->Unlock(); return E_OUTOFMEMORY; }
        sws_scale(st.sws, frame->data, frame->linesize, 0, frame->height,
                  planes, strides);
        buffer->Unlock();
        buffer->SetCurrentLength(size);
        sample->AddBuffer(buffer.Get());
        if (frame->duration > 0) sample->SetSampleDuration(frame->duration);
    } else {
        bool floatOut = IsEqualGUID(outSubtype, MFAudioFormat_Float) != FALSE;
        int outRate = frame->sample_rate;
        int outChannels = frame->ch_layout.nb_channels;
        UINT32 v = 0;
        if (SUCCEEDED(st.currentType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v > 0)
            outRate = (int)v;
        if (SUCCEEDED(st.currentType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
            outChannels = (int)v;
        AVChannelLayout outLayout{};
        av_channel_layout_default(&outLayout, outChannels);
        AVSampleFormat outFmt = floatOut ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16;
        if (!st.swr) {
            if (swr_alloc_set_opts2(&st.swr, &outLayout, outFmt, outRate,
                                    &frame->ch_layout,
                                    (AVSampleFormat)frame->format,
                                    frame->sample_rate, 0, nullptr) < 0 ||
                swr_init(st.swr) < 0) {
                av_channel_layout_uninit(&outLayout);
                return E_OUTOFMEMORY;
            }
        }
        av_channel_layout_uninit(&outLayout);
        int64_t outSamples = swr_get_out_samples(st.swr, frame->nb_samples);
        if (outSamples < 0) outSamples = frame->nb_samples;
        int bytesPerSample = floatOut ? 4 : 2;
        DWORD size = (DWORD)(outSamples * outChannels * bytesPerSample);
        ComPtr<CBuffer> buffer(new CBuffer(size ? size : 1));
        BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
        buffer->Lock(&dest, &maxLen, &curLen);
        uint8_t* outPlanes[1] = { dest };
        int converted = swr_convert(st.swr, outPlanes, (int)outSamples,
                                    (const uint8_t**)frame->data, frame->nb_samples);
        buffer->Unlock();
        if (converted < 0) return MF_E_INVALIDREQUEST;
        DWORD actual = (DWORD)(converted * outChannels * bytesPerSample);
        buffer->SetCurrentLength(actual);
        sample->AddBuffer(buffer.Get());
        if (outRate > 0)
            sample->SetSampleDuration((LONGLONG)converted * 10000000 / outRate);
    }
    *ppSample = sample.Detach();
    return S_OK;
}

HRESULT CSourceReader::DecodePacket(StreamState& st, const PendingPacket& pending) {
    HRESULT hr = OpenDecoder(st);
    if (FAILED(hr)) return hr;
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) return E_OUTOFMEMORY;
    if (!pending.data.empty()) {
        if (av_new_packet(pkt, (int)pending.data.size()) < 0) {
            av_packet_free(&pkt);
            return E_OUTOFMEMORY;
        }
        memcpy(pkt->data, pending.data.data(), pending.data.size());
    }
    pkt->pts = pending.time100ns;
    pkt->dts = pending.time100ns;
    pkt->duration = pending.duration100ns;
    if (pending.keyframe) pkt->flags |= AV_PKT_FLAG_KEY;
    int r = avcodec_send_packet(st.dec, pkt);
    av_packet_free(&pkt);
    if (r < 0 && r != AVERROR(EAGAIN)) return S_OK; // skip undecodable packet
    AVFrame* frame = av_frame_alloc();
    if (!frame) return E_OUTOFMEMORY;
    while (avcodec_receive_frame(st.dec, frame) >= 0) {
        ComPtr<IMFSample> sample;
        if (SUCCEEDED(MakeDecodedSample(st, frame, sample.ReleaseAndGetAddressOf())))
            st.decodedQueue.push_back(sample);
        av_frame_unref(frame);
    }
    av_frame_free(&frame);
    return S_OK;
}

HRESULT CSourceReader::FlushDecoder(StreamState& st) {
    if (!st.dec || st.decoderFlushed) return S_OK;
    st.decoderFlushed = true;
    avcodec_send_packet(st.dec, nullptr);
    AVFrame* frame = av_frame_alloc();
    if (!frame) return E_OUTOFMEMORY;
    while (avcodec_receive_frame(st.dec, frame) >= 0) {
        ComPtr<IMFSample> sample;
        if (SUCCEEDED(MakeDecodedSample(st, frame, sample.ReleaseAndGetAddressOf())))
            st.decodedQueue.push_back(sample);
        av_frame_unref(frame);
    }
    av_frame_free(&frame);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CSourceReader::ReadSample(DWORD index, DWORD /*flags*/,
                                                    DWORD* actualindex, DWORD* sampleflags,
                                                    LONGLONG* timestamp, IMFSample** sample) {
    if (!sample) return E_POINTER;
    *sample = nullptr;
    if (actualindex) *actualindex = index;
    if (sampleflags) *sampleflags = 0;
    if (timestamp) *timestamp = 0;
    std::lock_guard<std::mutex> lock_(m_lock);
    int want = ResolveStreamIndex(index, true);
    if (want == -1) return MF_E_INVALIDSTREAMNUMBER;

    for (;;) {
        // Feed pending compressed packets into decode-mode streams.
        for (size_t i = 0; i < m_streams.size(); i++) {
            StreamState& st = *m_streams[i];
            while (st.decode && !m_pending[i].empty()) {
                PendingPacket pending = std::move(m_pending[i].front());
                m_pending[i].pop_front();
                HRESULT hr = DecodePacket(st, pending);
                if (FAILED(hr)) return hr;
            }
        }
        // Deliver a ready sample.
        for (size_t i = 0; i < m_streams.size(); i++) {
            if (want >= 0 && (int)i != want) continue;
            if (want < 0 && !m_streams[i]->selected) continue;
            StreamState& st = *m_streams[i];
            ComPtr<IMFSample> out;
            if (st.decode) {
                if (st.decodedQueue.empty()) continue;
                out = st.decodedQueue.front();
                st.decodedQueue.pop_front();
            } else {
                if (m_pending[i].empty()) continue;
                PendingPacket pending = std::move(m_pending[i].front());
                m_pending[i].pop_front();
                ComPtr<CSample> s(new CSample());
                ComPtr<CBuffer> buffer(new CBuffer((DWORD)pending.data.size()));
                if (!pending.data.empty()) {
                    BYTE* dest = nullptr; DWORD maxLen = 0, curLen = 0;
                    buffer->Lock(&dest, &maxLen, &curLen);
                    memcpy(dest, pending.data.data(), pending.data.size());
                    buffer->Unlock();
                    buffer->SetCurrentLength((DWORD)pending.data.size());
                }
                s->AddBuffer(buffer.Get());
                s->SetSampleTime(pending.time100ns);
                if (pending.duration100ns > 0)
                    s->SetSampleDuration(pending.duration100ns);
                if (pending.keyframe)
                    s->SetUINT32(MFSampleExtension_CleanPoint, 1);
                out = ComPtr<IMFSample>(s.Get());
                out->AddRef();
            }
            if (actualindex) *actualindex = (DWORD)i;
            LONGLONG t = 0;
            if (timestamp && SUCCEEDED(out->GetSampleTime(&t))) *timestamp = t;
            *sample = out.Detach();
            return S_OK;
        }
        if (m_eof) {
            bool produced = false;
            for (auto& st : m_streams) {
                if (st->decode && !st->decoderFlushed) {
                    FlushDecoder(*st);
                    if (!st->decodedQueue.empty()) produced = true;
                }
            }
            if (produced) continue;
            if (sampleflags) *sampleflags |= MF_SOURCE_READERF_ENDOFSTREAM;
            if (actualindex && want >= 0) *actualindex = (DWORD)want;
            return S_OK;
        }
        HRESULT hr = PumpOnePacket(want);
        if (FAILED(hr)) return hr;
        // S_FALSE = EOF reached; loop to flush decoders / report EOS.
    }
}

// ============================================================================
// CSinkWriter
// Basic muxer: stream-copy compressed samples (H.264/AAC/...) or encode raw
// NV12/RGB32/PCM/Float input with FFmpeg encoders, into the container the
// URL extension implies (mp4/mkv/mov/avi/webm/mp3/m4a/flac/wav/...).
// ============================================================================
CSinkWriter::StreamState::~StreamState() {
    if (sws) sws_freeContext(sws);
    if (swr) swr_free(&swr);
    if (audioFifo) av_audio_fifo_free((AVAudioFifo*)audioFifo);
    if (enc) avcodec_free_context(&enc);
}
CSinkWriter::CSinkWriter(const wchar_t* url, IMFByteStream* byteStream)
    : m_url(url ? url : L""), m_byteStream(byteStream) {
    if (m_byteStream) m_byteStream->AddRef();
}
CSinkWriter::~CSinkWriter() {
    if (m_fmt && !m_finalized) {
        // Best effort: do not leave a header-only file unclosed.
        if (m_writing) av_write_trailer(m_fmt);
    }
    if (m_fmt) {
        if (m_avio) m_fmt->pb = nullptr;
        else if (m_fmt->pb && !(m_fmt->oformat->flags & AVFMT_NOFILE))
            avio_closep(&m_fmt->pb);
        avformat_free_context(m_fmt);
    }
    if (m_avio) avio_context_free(&m_avio);
}
SHIM_IUNKNOWN_IMPL(CSinkWriter, IMFSinkWriter)

HRESULT STDMETHODCALLTYPE CSinkWriter::AddStream(IMFMediaType* type, DWORD* index) {
    if (!type || !index) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_writing) return MF_E_INVALIDREQUEST;
    GUID major = GUID_NULL;
    if (FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major))) return MF_E_INVALIDMEDIATYPE;
    auto st = std::make_unique<StreamState>();
    st->video = IsEqualGUID(major, MFMediaType_Video) != FALSE;
    if (!st->video && !IsEqualGUID(major, MFMediaType_Audio))
        return MF_E_INVALIDMEDIATYPE;
    HRESULT hr = CloneMediaType(type, st->targetType.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    *index = (DWORD)m_streams.size();
    m_streams.push_back(std::move(st));
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSinkWriter::SetInputMediaType(DWORD index, IMFMediaType* type, IMFAttributes* /*parameters*/) {
    if (!type) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index >= m_streams.size()) return MF_E_INVALIDSTREAMNUMBER;
    if (m_writing) return MF_E_INVALIDREQUEST;
    StreamState& st = *m_streams[index];
    GUID inMajor = GUID_NULL, inSubtype = GUID_NULL;
    GUID targetMajor = GUID_NULL, targetSubtype = GUID_NULL;
    if (FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &inMajor)) ||
        FAILED(type->GetGUID(MF_MT_SUBTYPE, &inSubtype)) ||
        FAILED(st.targetType->GetGUID(MF_MT_MAJOR_TYPE, &targetMajor)) ||
        FAILED(st.targetType->GetGUID(MF_MT_SUBTYPE, &targetSubtype)))
        return MF_E_INVALIDMEDIATYPE;
    if (!IsEqualGUID(inMajor, targetMajor)) return MF_E_INVALIDMEDIATYPE;
    if (IsEqualGUID(inSubtype, targetSubtype)) {
        st.encode = false; // stream copy (also raw->same-raw)
        if (IsRawSubtype(inSubtype)) st.encode = true; // raw needs a muxable codec
    } else if (IsRawSubtype(inSubtype) && !IsRawSubtype(targetSubtype)) {
        st.encode = true;
    } else {
        return MF_E_INVALIDMEDIATYPE; // transcode compressed->other not supported
    }
    return CloneMediaType(type, st.inputType.ReleaseAndGetAddressOf());
}

namespace {
int AvioWrite(void* opaque, const uint8_t* buf, int bufSize) {
    IMFByteStream* stream = (IMFByteStream*)opaque;
    ULONG written = 0;
    HRESULT hr = stream->Write(buf, (ULONG)bufSize, &written);
    if (FAILED(hr) || written == 0) return AVERROR(EIO);
    return (int)written;
}
// Explicit URL-extension -> muxer mapping for the containers the Star
// media sinks support (src/MfSink.cpp). MfSink.cpp itself cannot be linked
// into the shim -- it calls real mfplat APIs (MFCreateAttributes,
// MFCreateDXGISurfaceBuffer, ...) that the shim replaces -- so the shim
// mirrors its container/codec choices here instead. Returns nullptr for
// other extensions (caller falls back to av_guess_format).
const char* MuxerNameForUrl(const std::string& path) {
    size_t dot = path.find_last_of('.');
    size_t slash = path.find_last_of("\\/");
    if (dot == std::string::npos ||
        (slash != std::string::npos && dot < slash))
        return nullptr;
    std::string ext = path.substr(dot + 1);
    for (auto& c : ext) c = (char)tolower((unsigned char)c);
    if (ext == "mkv" || ext == "mka" || ext == "mks") return "matroska";
    if (ext == "webm") return "webm";
    if (ext == "mp4" || ext == "m4v" || ext == "m4a") return "mp4";
    if (ext == "mov") return "mov";
    if (ext == "avi") return "avi";
    if (ext == "ogg" || ext == "oga" || ext == "ogv" || ext == "opus") return "ogg";
    if (ext == "asf" || ext == "wmv" || ext == "wma") return "asf";
    return nullptr;
}

// Raw target type (NV12/RGB32/PCM/Float) into a Star-sink container: pick
// the same encode codec MfSink.cpp picks instead of muxing raw frames
// (which WebM/MP4/... reject). Returns false for other containers, where
// the caller keeps the raw codec (e.g. PCM into WAV).
bool PickRawEncodeCodec(const char* muxerName, bool video,
                        AVCodecID& codecId, const AVCodec*& encoder) {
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
    if (!muxerName) return false;
    const Candidate* table = nullptr;
    size_t count = 0;
    if (video) {
        if (!strcmp(muxerName, "webm")) { table = kWebmVideo; count = 2; }
        else if (!strcmp(muxerName, "ogg")) { table = kOggVideo; count = 1; }
        else if (!strcmp(muxerName, "asf")) { table = kAsfVideo; count = 2; }
        else if (!strcmp(muxerName, "matroska") || !strcmp(muxerName, "mp4") ||
                 !strcmp(muxerName, "mov") || !strcmp(muxerName, "avi")) {
            table = kDefaultVideo; count = 2;
        } else return false;
    } else {
        if (!strcmp(muxerName, "webm") || !strcmp(muxerName, "ogg")) {
            table = kWebmOggAudio; count = 2;
        } else if (!strcmp(muxerName, "asf")) { table = kAsfAudio; count = 2; }
        else if (!strcmp(muxerName, "matroska") || !strcmp(muxerName, "mp4") ||
                 !strcmp(muxerName, "mov") || !strcmp(muxerName, "avi")) {
            table = kDefaultAudio; count = 3;
        } else return false;
    }
    for (size_t i = 0; i < count; i++) {
        for (const char* name : table[i].names) {
            if (!name) continue;
            // *_mf encoders wrap Media Foundation: never recurse into MF.
            size_t len = strlen(name);
            if (len > 3 && !strcmp(name + len - 3, "_mf")) continue;
            const AVCodec* codec = avcodec_find_encoder_by_name(name);
            if (codec) {
                codecId = table[i].codec;
                encoder = codec;
                return true;
            }
        }
    }
    return false; // no encoder in this build: caller reports invalid type
}

const AVCodec* FindEncoderForSubtype(REFGUID subtype, AVCodecID codecId) {
    static const struct { const char* names; } kUnused[] = {};
    (void)kUnused;
    const char* candidates[3] = { nullptr, nullptr, nullptr };
    if (codecId == AV_CODEC_ID_H264) { candidates[0] = "libx264"; candidates[1] = "libopenh264"; }
    else if (codecId == AV_CODEC_ID_HEVC) { candidates[0] = "libx265"; }
    else if (codecId == AV_CODEC_ID_AV1) { candidates[0] = "libsvtav1"; candidates[1] = "libaom-av1"; }
    else if (codecId == AV_CODEC_ID_VP9) { candidates[0] = "libvpx-vp9"; }
    else if (codecId == AV_CODEC_ID_VP8) { candidates[0] = "libvpx"; }
    else if (codecId == AV_CODEC_ID_MP3) { candidates[0] = "libmp3lame"; }
    else if (codecId == AV_CODEC_ID_OPUS) { candidates[0] = "libopus"; candidates[1] = "opus"; }
    else if (codecId == AV_CODEC_ID_VORBIS) { candidates[0] = "libvorbis"; candidates[1] = "vorbis"; }
    else if (codecId == AV_CODEC_ID_RAWVIDEO) {
        candidates[0] = IsEqualGUID(subtype, MFVideoFormat_NV12) ? "rawvideo" : "rawvideo";
    }
    for (const char* name : candidates) {
        if (!name) continue;
        const AVCodec* codec = avcodec_find_encoder_by_name(name);
        if (codec) return codec;
    }
    return avcodec_find_encoder(codecId);
}
} // namespace

HRESULT CSinkWriter::OpenOutputLocked() {
    std::string urlUtf8 = WideToUtf8(m_url.c_str());
    std::string path = urlUtf8;
    if (path.rfind("file:///", 0) == 0) path = path.substr(8);
    else if (path.rfind("file://", 0) == 0) path = path.substr(7);
    const AVOutputFormat* format = nullptr;
    // Star-sink containers first (mkv/webm/mp4/mov/avi/ogg/asf by
    // extension, mirroring MfSink.cpp), then FFmpeg's guess, then MP4.
    if (const char* muxer = MuxerNameForUrl(path))
        format = av_guess_format(muxer, nullptr, nullptr);
    if (!format && !path.empty())
        format = av_guess_format(nullptr, path.c_str(), nullptr);
    if (!format) format = av_guess_format("mp4", nullptr, nullptr);
    if (!format) return MF_E_INVALIDMEDIATYPE;
    if (avformat_alloc_output_context2(&m_fmt, format, nullptr,
                                       path.empty() ? nullptr : path.c_str()) < 0)
        return E_OUTOFMEMORY;

    for (auto& stPtr : m_streams) {
        StreamState& st = *stPtr;
        if (!st.inputType) return MF_E_NOT_INITIALIZED;
        GUID targetSubtype = GUID_NULL, inputSubtype = GUID_NULL;
        st.targetType->GetGUID(MF_MT_SUBTYPE, &targetSubtype);
        st.inputType->GetGUID(MF_MT_SUBTYPE, &inputSubtype);
        bool isVideo = false;
        AVCodecID codecId = CodecIdForSubtype(targetSubtype, &isVideo);
        if (codecId == AV_CODEC_ID_NONE) return MF_E_INVALIDMEDIATYPE;
        // Raw target (PCM/NV12): pick the matching raw codec.
        if (IsEqualGUID(targetSubtype, MFAudioFormat_PCM)) codecId = AV_CODEC_ID_PCM_S16LE;
        else if (IsEqualGUID(targetSubtype, MFAudioFormat_Float)) codecId = AV_CODEC_ID_PCM_F32LE;
        else if (IsEqualGUID(targetSubtype, MFVideoFormat_NV12) ||
                 IsEqualGUID(targetSubtype, MFVideoFormat_RGB32)) codecId = AV_CODEC_ID_RAWVIDEO;

        st.avStream = avformat_new_stream(m_fmt, nullptr);
        if (!st.avStream) return E_OUTOFMEMORY;
        AVCodecParameters* par = st.avStream->codecpar;
        par->codec_type = st.video ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO;
        par->codec_id = codecId;
        UINT64 frameSize = 0;
        if (SUCCEEDED(st.inputType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)) &&
            (frameSize >> 32) > 0) {
            par->width = (int)(frameSize >> 32);
            par->height = (int)(frameSize & 0xFFFFFFFF);
        }
        UINT32 v = 0;
        if (SUCCEEDED(st.inputType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)))
            par->sample_rate = (int)v;
        if (SUCCEEDED(st.inputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
            av_channel_layout_default(&par->ch_layout, (int)v);
        if (SUCCEEDED(st.targetType->GetUINT32(MF_MT_AVG_BITRATE, &v)) && v > 0)
            par->bit_rate = v;

        if (!st.encode) {
            // Stream copy: extradata from the input type, if any.
            UINT32 extraSize = 0;
            if (SUCCEEDED(st.inputType->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &extraSize)) &&
                extraSize > 0) {
                par->extradata = (uint8_t*)av_mallocz(extraSize + AV_INPUT_BUFFER_PADDING_SIZE);
                if (par->extradata &&
                    SUCCEEDED(st.inputType->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER,
                                                    par->extradata, extraSize, &extraSize)))
                    par->extradata_size = (int)extraSize;
            }
            // WebM only carries VP8/VP9/AV1 + Opus/Vorbis; fail cleanly
            // here instead of at avformat_write_header.
            if (!strcmp(m_fmt->oformat->name, "webm") &&
                codecId != AV_CODEC_ID_VP8 && codecId != AV_CODEC_ID_VP9 &&
                codecId != AV_CODEC_ID_AV1 && codecId != AV_CODEC_ID_OPUS &&
                codecId != AV_CODEC_ID_VORBIS)
                return MF_E_INVALIDMEDIATYPE;
            st.avStream->time_base = AVRational{1, 10000000};
            continue;
        }

        const AVCodec* encoder = nullptr;
        if (IsRawSubtype(targetSubtype)) {
            const char* muxer = m_fmt->oformat->name;
            bool starContainer = !strcmp(muxer, "matroska") ||
                                 !strcmp(muxer, "webm") || !strcmp(muxer, "mp4") ||
                                 !strcmp(muxer, "mov") || !strcmp(muxer, "avi") ||
                                 !strcmp(muxer, "ogg") || !strcmp(muxer, "asf");
            if (PickRawEncodeCodec(muxer, st.video, codecId, encoder)) {
                par->codec_id = codecId; // container codec, not rawvideo/PCM
            } else if (starContainer) {
                return MF_E_INVALIDMEDIATYPE; // no container encoder in build
            } else {
                encoder = FindEncoderForSubtype(targetSubtype, codecId);
            }
        } else {
            encoder = FindEncoderForSubtype(targetSubtype, codecId);
        }
        if (!encoder) return MF_E_INVALIDMEDIATYPE; // no encoder in this FFmpeg build
        st.enc = avcodec_alloc_context3(encoder);
        if (!st.enc) return E_OUTOFMEMORY;
        if (st.video) {
            st.enc->width = par->width;
            st.enc->height = par->height;
            if (st.enc->width <= 0 || st.enc->height <= 0) return MF_E_INVALIDMEDIATYPE;
            UINT64 frameRate = 0;
            int fpsNum = 30, fpsDen = 1;
            if (SUCCEEDED(st.inputType->GetUINT64(MF_MT_FRAME_RATE, &frameRate)) &&
                (frameRate >> 32) > 0 && (frameRate & 0xFFFFFFFF) > 0) {
                fpsNum = (int)(frameRate >> 32);
                fpsDen = (int)(frameRate & 0xFFFFFFFF);
            }
            st.enc->time_base = AVRational{fpsDen, fpsNum};
            st.enc->framerate = AVRational{fpsNum, fpsDen};
            st.enc->pix_fmt = AV_PIX_FMT_YUV420P;
            {
                const AVPixelFormat* pixFmts = nullptr;
                if (avcodec_get_supported_config(st.enc, encoder,
                        AV_CODEC_CONFIG_PIX_FORMAT, 0,
                        (const void**)&pixFmts, nullptr) >= 0 && pixFmts) {
                    st.enc->pix_fmt = pixFmts[0];
                    for (int i = 0; pixFmts[i] != AV_PIX_FMT_NONE; i++)
                        if (pixFmts[i] == AV_PIX_FMT_YUV420P)
                            st.enc->pix_fmt = AV_PIX_FMT_YUV420P;
                }
            }
            if (codecId == AV_CODEC_ID_RAWVIDEO)
                st.enc->pix_fmt = IsEqualGUID(targetSubtype, MFVideoFormat_RGB32)
                                      ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
            st.enc->bit_rate = par->bit_rate > 0 ? par->bit_rate : 4000000;
            UINT32 keySpacing = 0;
            st.enc->gop_size =
                SUCCEEDED(st.targetType->GetUINT32(MF_MT_MAX_KEYFRAME_SPACING, &keySpacing)) &&
                        keySpacing > 0
                    ? (int)keySpacing : 250;
            if (m_fmt->oformat->flags & AVFMT_GLOBALHEADER)
                st.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            av_opt_set(st.enc->priv_data, "preset", "veryfast", 0); // x264/x265, ignored otherwise
        } else {
            st.enc->sample_rate = par->sample_rate > 0 ? par->sample_rate : 44100;
            int channels = par->ch_layout.nb_channels > 0 ? par->ch_layout.nb_channels : 2;
            av_channel_layout_default(&st.enc->ch_layout, channels);
            st.enc->time_base = AVRational{1, st.enc->sample_rate};
            st.enc->sample_fmt = AV_SAMPLE_FMT_FLTP;
            {
                const AVSampleFormat* sampleFmts = nullptr;
                if (avcodec_get_supported_config(st.enc, encoder,
                        AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                        (const void**)&sampleFmts, nullptr) >= 0 && sampleFmts)
                    st.enc->sample_fmt = sampleFmts[0];
            }
            if (codecId == AV_CODEC_ID_PCM_S16LE) st.enc->sample_fmt = AV_SAMPLE_FMT_S16;
            if (codecId == AV_CODEC_ID_PCM_F32LE) st.enc->sample_fmt = AV_SAMPLE_FMT_FLT;
            st.enc->bit_rate = par->bit_rate > 0 ? par->bit_rate : 128000;
            if (m_fmt->oformat->flags & AVFMT_GLOBALHEADER)
                st.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        st.enc->thread_count = 1; // deterministic; threaded x264 faults under Wine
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

    if (!(m_fmt->oformat->flags & AVFMT_NOFILE)) {
        if (m_byteStream) {
            const int kAvioSize = 64 * 1024;
            m_avioBuffer = (uint8_t*)av_malloc(kAvioSize);
            if (!m_avioBuffer) return E_OUTOFMEMORY;
            m_avio = avio_alloc_context(m_avioBuffer, kAvioSize, 1,
                                        m_byteStream.Get(), nullptr,
                                        &AvioWrite, &AvioSeek);
            if (!m_avio) { av_freep(&m_avioBuffer); return E_OUTOFMEMORY; }
            m_fmt->pb = m_avio;
            m_fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
        } else {
            if (path.empty()) return E_INVALIDARG;
            if (avio_open(&m_fmt->pb, path.c_str(), AVIO_FLAG_WRITE) < 0)
                return MF_E_INVALIDREQUEST;
        }
    }
    AVDictionary* opts = nullptr;
    if (strcmp(m_fmt->oformat->name, "mp4") == 0 ||
        strcmp(m_fmt->oformat->name, "mov") == 0)
        av_dict_set(&opts, "movflags", "+faststart", 0);
    int r = avformat_write_header(m_fmt, &opts);
    av_dict_free(&opts);
    if (r < 0) return MF_E_INVALIDREQUEST;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CSinkWriter::BeginWriting() {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_writing) return MF_E_INVALIDREQUEST;
    if (m_streams.empty()) return MF_E_NOT_INITIALIZED;
    HRESULT hr = OpenOutputLocked();
    if (FAILED(hr)) return hr;
    m_writing = true;
    return S_OK;
}

HRESULT CSinkWriter::WriteEncodedFrameLocked(StreamState& st, AVFrame* frame) {
    int r = avcodec_send_frame(st.enc, frame);
    if (r < 0 && r != AVERROR(EAGAIN)) return MF_E_INVALIDREQUEST;
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) return E_OUTOFMEMORY;
    while (avcodec_receive_packet(st.enc, pkt) >= 0) {
        pkt->stream_index = st.avStream->index;
        av_packet_rescale_ts(pkt, st.enc->time_base, st.avStream->time_base);
        st.bytesWritten += (uint64_t)pkt->size;
        av_interleaved_write_frame(m_fmt, pkt);
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    return S_OK;
}

HRESULT CSinkWriter::FlushEncoderLocked(StreamState& st) {
    if (!st.encode || !st.enc) return S_OK;
    // Drain any FIFO audio first.
    if (!st.video && st.audioFifo) {
        AVAudioFifo* fifo = (AVAudioFifo*)st.audioFifo;
        while (av_audio_fifo_size(fifo) > 0) {
            int want = std::min(av_audio_fifo_size(fifo),
                                st.enc->frame_size > 0 ? st.enc->frame_size
                                                       : av_audio_fifo_size(fifo));
            AVFrame* frame = av_frame_alloc();
            if (!frame) return E_OUTOFMEMORY;
            frame->nb_samples = want;
            frame->format = st.enc->sample_fmt;
            frame->sample_rate = st.enc->sample_rate;
            av_channel_layout_copy(&frame->ch_layout, &st.enc->ch_layout);
            if (av_frame_get_buffer(frame, 0) < 0) { av_frame_free(&frame); return E_OUTOFMEMORY; }
            av_audio_fifo_read(fifo, (void**)frame->data, want);
            frame->pts = st.nextPts;
            st.nextPts += want;
            WriteEncodedFrameLocked(st, frame);
            av_frame_free(&frame);
        }
    }
    return WriteEncodedFrameLocked(st, nullptr);
}

HRESULT STDMETHODCALLTYPE CSinkWriter::WriteSample(DWORD index, IMFSample* sample) {
    if (!sample) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (!m_writing || m_finalized) return MF_E_INVALIDREQUEST;
    if (index >= m_streams.size()) return MF_E_INVALIDSTREAMNUMBER;
    StreamState& st = *m_streams[index];
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = sample->ConvertToContiguousBuffer(buffer.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    BYTE* data = nullptr; DWORD maxLen = 0, curLen = 0;
    hr = buffer->Lock(&data, &maxLen, &curLen);
    if (FAILED(hr)) return hr;
    LONGLONG sampleTime = 0, sampleDuration = 0;
    sample->GetSampleTime(&sampleTime);
    sample->GetSampleDuration(&sampleDuration);
    st.samplesWritten++;

    if (!st.encode) {
        AVPacket* pkt = av_packet_alloc();
        if (!pkt) { buffer->Unlock(); return E_OUTOFMEMORY; }
        if (av_new_packet(pkt, (int)curLen) < 0) {
            av_packet_free(&pkt); buffer->Unlock(); return E_OUTOFMEMORY;
        }
        memcpy(pkt->data, data, curLen);
        buffer->Unlock();
        pkt->stream_index = st.avStream->index;
        pkt->pts = RescaleFrom100ns(sampleTime, st.avStream->time_base);
        // MF samples carry PTS only; synthesize a monotonic DTS for
        // stream-copy. Video packets arrive in decode order with B-frame
        // PTS reordering, so DTS advances by sample duration from an
        // initial reorder-delay offset instead of following PTS.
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
        pkt->dts = RescaleFrom100ns(dts100ns, st.avStream->time_base);
        pkt->duration = sampleDuration > 0
                            ? RescaleFrom100ns(sampleDuration, st.avStream->time_base) : 0;
        UINT32 clean = 0;
        if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean)
            pkt->flags |= AV_PKT_FLAG_KEY;
        st.bytesWritten += curLen;
        int r = av_interleaved_write_frame(m_fmt, pkt);
        av_packet_free(&pkt);
        return r < 0 ? MF_E_INVALIDREQUEST : S_OK;
    }

    if (st.video) {
        GUID inputSubtype = GUID_NULL;
        st.inputType->GetGUID(MF_MT_SUBTYPE, &inputSubtype);
        bool rgb32 = IsEqualGUID(inputSubtype, MFVideoFormat_RGB32) != FALSE;
        int inW = st.enc->width, inH = st.enc->height;
        UINT64 frameSize = 0;
        if (SUCCEEDED(st.inputType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)) &&
            (frameSize >> 32) > 0) {
            inW = (int)(frameSize >> 32);
            inH = (int)(frameSize & 0xFFFFFFFF);
        }
        AVFrame* frame = av_frame_alloc();
        if (!frame) { buffer->Unlock(); return E_OUTOFMEMORY; }
        frame->width = st.enc->width;
        frame->height = st.enc->height;
        frame->format = st.enc->pix_fmt;
        if (av_frame_get_buffer(frame, 32) < 0) {
            av_frame_free(&frame); buffer->Unlock(); return E_OUTOFMEMORY;
        }
        AVPixelFormat inFmt = rgb32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
        const uint8_t* inPlanes[4] = { data, data + (size_t)inW * inH, nullptr, nullptr };
        int inStrides[4] = { rgb32 ? inW * 4 : inW, inW, 0, 0 };
        // Equal-size NV12/RGB32 -> YUV420P/NV12 by hand: swscale's SIMD
        // paths fault on this input under Wine (observed AVX-512 host).
        bool manual = false;
        if (inW == st.enc->width && inH == st.enc->height &&
            (st.enc->pix_fmt == AV_PIX_FMT_YUV420P || st.enc->pix_fmt == AV_PIX_FMT_NV12)) {
            manual = true;
            // Copy out of the caller's buffer first (padded, own heap).
            std::vector<uint8_t> owned(data, data + curLen);
            const uint8_t* srcData = owned.data();
            if (!rgb32) {
                for (int y = 0; y < inH; y++)
                    memcpy(frame->data[0] + (size_t)y * frame->linesize[0],
                           srcData + (size_t)y * inW, inW);
                const uint8_t* uv = srcData + (size_t)inW * inH;
                if (st.enc->pix_fmt == AV_PIX_FMT_NV12) {
                    for (int y = 0; y < inH / 2; y++)
                        memcpy(frame->data[1] + (size_t)y * frame->linesize[1],
                               uv + (size_t)y * inW, inW);
                } else {
                    for (int y = 0; y < inH / 2; y++)
                        for (int x = 0; x < inW / 2; x++) {
                            frame->data[1][(size_t)y * frame->linesize[1] + x] = uv[(size_t)y * inW + x * 2];
                            frame->data[2][(size_t)y * frame->linesize[2] + x] = uv[(size_t)y * inW + x * 2 + 1];
                        }
                }
            } else {
                auto clip = [](int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
                for (int y = 0; y < inH; y++)
                    for (int x = 0; x < inW; x++) {
                        const uint8_t* px = srcData + ((size_t)y * inW + x) * 4;
                        int b = px[0], g = px[1], r = px[2];
                        frame->data[0][(size_t)y * frame->linesize[0] + x] =
                            clip(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
                        if ((x & 1) == 0 && (y & 1) == 0) {
                            int u = clip(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
                            int v = clip(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
                            if (st.enc->pix_fmt == AV_PIX_FMT_NV12) {
                                frame->data[1][(size_t)(y / 2) * frame->linesize[1] + x] = (uint8_t)u;
                                frame->data[1][(size_t)(y / 2) * frame->linesize[1] + x + 1] = (uint8_t)v;
                            } else {
                                frame->data[1][(size_t)(y / 2) * frame->linesize[1] + x / 2] = (uint8_t)u;
                                frame->data[2][(size_t)(y / 2) * frame->linesize[2] + x / 2] = (uint8_t)v;
                            }
                        }
                    }
            }
        }
        if (!manual) {
            st.sws = sws_getCachedContext(st.sws, inW, inH, inFmt,
                                          st.enc->width, st.enc->height,
                                          st.enc->pix_fmt, SWS_BILINEAR,
                                          nullptr, nullptr, nullptr);
            if (!st.sws) { av_frame_free(&frame); buffer->Unlock(); return E_OUTOFMEMORY; }
            sws_scale(st.sws, inPlanes, inStrides, 0, inH, frame->data, frame->linesize);
        }
        buffer->Unlock();
        frame->pts = RescaleFrom100ns(sampleTime, st.enc->time_base);
        hr = WriteEncodedFrameLocked(st, frame);
        av_frame_free(&frame);
        return hr;
    }

    // Audio encode: convert input to encoder format, FIFO to frame_size.
    GUID inputSubtype = GUID_NULL;
    st.inputType->GetGUID(MF_MT_SUBTYPE, &inputSubtype);
    bool floatIn = IsEqualGUID(inputSubtype, MFAudioFormat_Float) != FALSE;
    int inRate = st.enc->sample_rate, inChannels = st.enc->ch_layout.nb_channels;
    UINT32 v = 0;
    if (SUCCEEDED(st.inputType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v > 0)
        inRate = (int)v;
    if (SUCCEEDED(st.inputType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v > 0)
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
        if (r < 0 || swr_init(st.swr) < 0) { buffer->Unlock(); return E_OUTOFMEMORY; }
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
        av_frame_free(&converted); buffer->Unlock(); return E_OUTOFMEMORY;
    }
    const uint8_t* inPlanes[1] = { data };
    int convertedSamples = swr_convert(st.swr, converted->data, (int)outCapacity,
                                       inPlanes, inSamples);
    buffer->Unlock();
    if (convertedSamples < 0) { av_frame_free(&converted); return MF_E_INVALIDREQUEST; }
    AVAudioFifo* fifo = (AVAudioFifo*)st.audioFifo;
    if (av_audio_fifo_realloc(fifo, av_audio_fifo_size(fifo) + convertedSamples) < 0) {
        av_frame_free(&converted); return E_OUTOFMEMORY;
    }
    av_audio_fifo_write(fifo, (void**)converted->data, convertedSamples);
    av_frame_free(&converted);
    int frameSize = st.enc->frame_size > 0 ? st.enc->frame_size : 0;
    while (frameSize > 0 && av_audio_fifo_size(fifo) >= frameSize) {
        AVFrame* frame = av_frame_alloc();
        if (!frame) return E_OUTOFMEMORY;
        frame->nb_samples = frameSize;
        frame->format = st.enc->sample_fmt;
        frame->sample_rate = st.enc->sample_rate;
        av_channel_layout_copy(&frame->ch_layout, &st.enc->ch_layout);
        if (av_frame_get_buffer(frame, 0) < 0) { av_frame_free(&frame); return E_OUTOFMEMORY; }
        av_audio_fifo_read(fifo, (void**)frame->data, frameSize);
        frame->pts = st.nextPts;
        st.nextPts += frameSize;
        hr = WriteEncodedFrameLocked(st, frame);
        av_frame_free(&frame);
        if (FAILED(hr)) return hr;
    }
    if (frameSize == 0 && av_audio_fifo_size(fifo) > 0) {
        // Encoder accepts any frame size (PCM/FLAC): write what we have.
        int want = av_audio_fifo_size(fifo);
        AVFrame* frame = av_frame_alloc();
        if (!frame) return E_OUTOFMEMORY;
        frame->nb_samples = want;
        frame->format = st.enc->sample_fmt;
        frame->sample_rate = st.enc->sample_rate;
        av_channel_layout_copy(&frame->ch_layout, &st.enc->ch_layout);
        if (av_frame_get_buffer(frame, 0) < 0) { av_frame_free(&frame); return E_OUTOFMEMORY; }
        av_audio_fifo_read(fifo, (void**)frame->data, want);
        frame->pts = st.nextPts;
        st.nextPts += want;
        hr = WriteEncodedFrameLocked(st, frame);
        av_frame_free(&frame);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSinkWriter::SendStreamTick(DWORD index, LONGLONG /*timestamp*/) {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index != MF_SINK_WRITER_ALL_STREAMS && index >= m_streams.size())
        return MF_E_INVALIDSTREAMNUMBER;
    return S_OK; // ticks are advisory; nothing to write for a gap
}
HRESULT STDMETHODCALLTYPE CSinkWriter::PlaceMarker(DWORD index, void* /*context*/) {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index != MF_SINK_WRITER_ALL_STREAMS && index >= m_streams.size())
        return MF_E_INVALIDSTREAMNUMBER;
    return S_OK; // no marker event queue in the shim; accepted and dropped
}
HRESULT STDMETHODCALLTYPE CSinkWriter::NotifyEndOfSegment(DWORD index) {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index != MF_SINK_WRITER_ALL_STREAMS && index >= m_streams.size())
        return MF_E_INVALIDSTREAMNUMBER;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSinkWriter::Flush(DWORD index) {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (!m_writing) return MF_E_INVALIDREQUEST;
    // Note: flushing an FFmpeg encoder ends that stream's input; callers
    // should Flush only before Finalize (the common pattern).
    if (index == MF_SINK_WRITER_ALL_STREAMS) {
        for (auto& st : m_streams) FlushEncoderLocked(*st);
        return S_OK;
    }
    if (index >= m_streams.size()) return MF_E_INVALIDSTREAMNUMBER;
    return FlushEncoderLocked(*m_streams[index]);
}
HRESULT STDMETHODCALLTYPE CSinkWriter::Finalize() {
    std::lock_guard<std::mutex> lock_(m_lock);
    if (!m_writing || m_finalized) return MF_E_INVALIDREQUEST;
    for (auto& st : m_streams) FlushEncoderLocked(*st);
    int r = av_write_trailer(m_fmt);
    m_finalized = true;
    m_writing = false;
    if (m_avio) {
        avio_flush(m_avio);
        if (m_byteStream) m_byteStream->Flush();
    } else if (m_fmt->pb && !(m_fmt->oformat->flags & AVFMT_NOFILE)) {
        avio_closep(&m_fmt->pb);
    }
    return r < 0 ? MF_E_INVALIDREQUEST : S_OK;
}
HRESULT STDMETHODCALLTYPE CSinkWriter::GetServiceForStream(DWORD, REFGUID, REFIID, void** object) {
    if (object) *object = nullptr;
    return E_NOTIMPL;
}
HRESULT STDMETHODCALLTYPE CSinkWriter::GetStatistics(DWORD index, MF_SINK_WRITER_STATISTICS* stats) {
    if (!stats) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index >= m_streams.size()) return MF_E_INVALIDSTREAMNUMBER;
    DWORD cb = stats->cb;
    memset(stats, 0, sizeof(*stats));
    stats->cb = cb ? cb : (DWORD)sizeof(*stats);
    stats->qwNumSamplesReceived = m_streams[index]->samplesWritten;
    stats->qwNumSamplesEncoded = m_streams[index]->samplesWritten;
    stats->qwNumSamplesProcessed = m_streams[index]->samplesWritten;
    stats->qwByteCountProcessed = m_streams[index]->bytesWritten;
    return S_OK;
}

// ============================================================================
// MFT activation / local registration
// ============================================================================
std::mutex& LocalMftLock() {
    static std::mutex lock;
    return lock;
}
std::vector<LocalMft>& LocalMfts() {
    static std::vector<LocalMft> locals;
    return locals;
}

CActivate::CActivate(IClassFactory* factory, const CLSID* clsid,
                     const wchar_t* friendlyName)
    : m_factory(factory) {
    if (m_factory) m_factory->AddRef();
    if (clsid) { m_clsid = *clsid; m_hasClsid = true; }
    if (friendlyName) m_attrs.SetString(MFT_FRIENDLY_NAME_Attribute, friendlyName);
    if (clsid) m_attrs.SetGUID(MFT_TRANSFORM_CLSID_Attribute, *clsid);
}
HRESULT STDMETHODCALLTYPE CActivate::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IMFAttributes) ||
        IsEqualGUID(riid, IID_IMFActivate)) {
        *ppv = static_cast<IMFActivate*>(this); AddRef(); return S_OK;
    }
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE CActivate::AddRef() { return RefCounted::AddRef(); }
ULONG STDMETHODCALLTYPE CActivate::Release() {
    ULONG n = (ULONG)(ref - 1);
    if (ReleaseRef()) delete this;
    return n;
}
SHIM_ATTRIBUTES_IMPL(CActivate)

HRESULT CreateViaShellExt(REFCLSID clsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    // StarPlayerShellExt.dll beside this shim DLL first (the app-local
    // install layout), then beside the executable, then the search path.
    std::vector<std::wstring> candidates;
    wchar_t path[MAX_PATH];
    if (g_shimModule && GetModuleFileNameW(g_shimModule, path, MAX_PATH)) {
        std::wstring dir(path);
        size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
            candidates.push_back(dir.substr(0, slash + 1) + L"StarPlayerShellExt.dll");
    }
    if (GetModuleFileNameW(nullptr, path, MAX_PATH)) {
        std::wstring dir(path);
        size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
            candidates.push_back(dir.substr(0, slash + 1) + L"StarPlayerShellExt.dll");
    }
    candidates.push_back(L"StarPlayerShellExt.dll");
    HMODULE module = nullptr;
    for (const auto& candidate : candidates) {
        module = LoadLibraryW(candidate.c_str());
        if (module) break;
    }
    if (!module) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    using DllGetClassObjectFn = HRESULT (STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    auto getClassObject = (DllGetClassObjectFn)GetProcAddress(module, "DllGetClassObject");
    if (!getClassObject) return E_NOTIMPL;
    ComPtr<IClassFactory> factory;
    HRESULT hr = getClassObject(clsid, IID_IClassFactory,
                                (void**)factory.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    return factory->CreateInstance(nullptr, riid, ppv);
}

HRESULT STDMETHODCALLTYPE CActivate::ActivateObject(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    HRESULT hr;
    if (m_factory) {
        hr = m_factory->CreateInstance(nullptr, riid, ppv);
    } else if (m_hasClsid) {
        hr = CreateViaShellExt(m_clsid, riid, ppv);
        if (FAILED(hr)) {
            // Fall back to normal COM activation (registered ShellExt).
            hr = CoCreateInstance(m_clsid, nullptr, CLSCTX_INPROC_SERVER, riid, ppv);
        }
    } else {
        return E_NOTIMPL;
    }
    if (SUCCEEDED(hr) && *ppv) {
        m_object = ComPtr<IUnknown>((IUnknown*)*ppv);
        m_object->AddRef();
    }
    return hr;
}
HRESULT STDMETHODCALLTYPE CActivate::ShutdownObject() {
    if (m_object) {
        ComPtr<IMFShutdown> shutdown;
        if (SUCCEEDED(m_object->QueryInterface(
                IID_IMFShutdown, (void**)shutdown.ReleaseAndGetAddressOf())))
            shutdown->Shutdown();
        m_object.Reset();
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CActivate::DetachObject() {
    m_object.Reset();
    return S_OK;
}

// ============================================================================
// CSampleCopierMft -- pass-through transform (MFCreateSampleCopierMFT)
// ============================================================================
SHIM_IUNKNOWN_IMPL(CSampleCopierMft, IMFTransform)
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetStreamLimits(DWORD* a, DWORD* b, DWORD* c, DWORD* d) {
    if (!a || !b || !c || !d) return E_POINTER;
    *a = *b = *c = *d = 1;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetStreamCount(DWORD* a, DWORD* b) {
    if (!a || !b) return E_POINTER;
    *a = *b = 1;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*) {
    return E_NOTIMPL; // fixed stream id 0 both sides
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO* info) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!info) return E_POINTER;
    memset(info, 0, sizeof(*info));
    info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES |
                    MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO* info) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!info) return E_POINTER;
    memset(info, 0, sizeof(*info));
    info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES |
                    MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                    MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetAttributes(IMFAttributes** attributes) {
    if (!attributes) return E_POINTER;
    return CreateAttributes(attributes);
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetInputStreamAttributes(DWORD id, IMFAttributes** attributes) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!attributes) return E_POINTER;
    return CreateAttributes(attributes);
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetOutputStreamAttributes(DWORD id, IMFAttributes** attributes) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!attributes) return E_POINTER;
    return CreateAttributes(attributes);
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::DeleteInputStream(DWORD) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE CSampleCopierMft::AddInputStreams(DWORD, DWORD*) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetInputAvailableType(DWORD id, DWORD index, IMFMediaType** type) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!type) return E_POINTER;
    *type = nullptr;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index > 0 || !m_outputType) return MF_E_NO_MORE_TYPES;
    return CloneMediaType(m_outputType.Get(), type);
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetOutputAvailableType(DWORD id, DWORD index, IMFMediaType** type) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!type) return E_POINTER;
    *type = nullptr;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (index > 0 || !m_inputType) return MF_E_NO_MORE_TYPES;
    return CloneMediaType(m_inputType.Get(), type);
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::SetInputType(DWORD id, IMFMediaType* type, DWORD flags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (flags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
    if (!type) { m_inputType.Reset(); return S_OK; }
    return CloneMediaType(type, m_inputType.ReleaseAndGetAddressOf());
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::SetOutputType(DWORD id, IMFMediaType* type, DWORD flags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (flags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
    if (!type) { m_outputType.Reset(); return S_OK; }
    return CloneMediaType(type, m_outputType.ReleaseAndGetAddressOf());
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetInputCurrentType(DWORD id, IMFMediaType** type) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!type) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    return CloneMediaType(m_inputType.Get(), type);
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetOutputCurrentType(DWORD id, IMFMediaType** type) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!type) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (!m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    return CloneMediaType(m_outputType.Get(), type);
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetInputStatus(DWORD id, DWORD* flags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!flags) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    *flags = m_pending ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::GetOutputStatus(DWORD* flags) {
    if (!flags) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    *flags = m_pending ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::SetOutputBounds(LONGLONG, LONGLONG) {
    return E_NOTIMPL;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::ProcessEvent(DWORD, IMFMediaEvent*) {
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR) {
    if (message == MFT_MESSAGE_COMMAND_FLUSH) {
        std::lock_guard<std::mutex> lock_(m_lock);
        m_pending.Reset();
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::ProcessInput(DWORD id, IMFSample* sample, DWORD) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!sample) return E_POINTER;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (m_pending) return MF_E_NOTACCEPTING;
    m_pending = ComPtr<IMFSample>(sample);
    m_pending->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE CSampleCopierMft::ProcessOutput(DWORD, DWORD count,
                                                          MFT_OUTPUT_DATA_BUFFER* samples,
                                                          DWORD* status) {
    if (!samples || count < 1) return E_POINTER;
    if (status) *status = 0;
    std::lock_guard<std::mutex> lock_(m_lock);
    if (!m_pending) return MF_E_TRANSFORM_NEED_MORE_INPUT;
    if (samples[0].pSample) {
        // Caller-provided sample: copy buffers + timing into it.
        DWORD bufferCount = 0;
        m_pending->GetBufferCount(&bufferCount);
        for (DWORD i = 0; i < bufferCount; i++) {
            ComPtr<IMFMediaBuffer> buffer;
            if (SUCCEEDED(m_pending->GetBufferByIndex(i, buffer.ReleaseAndGetAddressOf())))
                samples[0].pSample->AddBuffer(buffer.Get());
        }
        LONGLONG t = 0, d = 0;
        if (SUCCEEDED(m_pending->GetSampleTime(&t))) samples[0].pSample->SetSampleTime(t);
        if (SUCCEEDED(m_pending->GetSampleDuration(&d))) samples[0].pSample->SetSampleDuration(d);
        DWORD flags = 0;
        if (SUCCEEDED(m_pending->GetSampleFlags(&flags))) samples[0].pSample->SetSampleFlags(flags);
        m_pending->CopyAllItems(samples[0].pSample);
    } else {
        samples[0].pSample = m_pending.Get();
        samples[0].pSample->AddRef();
    }
    samples[0].dwStatus = 0;
    samples[0].pEvents = nullptr;
    m_pending.Reset();
    return S_OK;
}

} // namespace shim

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        shim::g_shimModule = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
