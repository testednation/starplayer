#include "WicMetadata.h"
#include <cstring>
#include <cwctype>

// Canonical blob keys (see WicMetadata.h for the accepted aliases).
static const wchar_t* const kExifKey = L"/app1/ifd/exif";
static const wchar_t* const kXmpKey = L"/xmp";
static const wchar_t* const kIccKey = L"/icc";

static std::wstring LowerWide(const std::wstring& s) {
    std::wstring out = s;
    for (auto& c : out) c = (wchar_t)towlower(c);
    return out;
}

// Maps a blob alias to its canonical key; returns nullptr if not a blob name.
static const wchar_t* CanonicalBlobKey(const std::wstring& name) {
    const std::wstring n = LowerWide(name);
    if (n == L"/app1/ifd/exif" || n == L"/exif" || n == L"exif") return kExifKey;
    if (n == L"/xmp" || n == L"xmp" || n == L"http://ns.adobe.com/xap/1.0/") return kXmpKey;
    if (n == L"/icc" || n == L"icc" || n == L"/app2/icc") return kIccKey;
    return nullptr;
}

// ============================================================================
// IEnumString over the reader's keys (snapshot taken at creation)
// ============================================================================
namespace {

class CStarEnumString : public IEnumString {
private:
    LONG m_cRef;
    std::vector<std::wstring> m_keys;
    size_t m_index;

public:
    explicit CStarEnumString(std::vector<std::wstring> keys)
        : m_cRef(1), m_keys(std::move(keys)), m_index(0) {
        DllAddRef();
    }
    ~CStarEnumString() { DllRelease(); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IEnumString)) {
            *ppv = static_cast<IEnumString*>(this);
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

    IFACEMETHODIMP Next(ULONG celt, LPOLESTR* rgelt, ULONG* pceltFetched) override {
        if (!rgelt) return E_POINTER;
        if (pceltFetched) *pceltFetched = 0;
        ULONG fetched = 0;
        while (fetched < celt && m_index < m_keys.size()) {
            const std::wstring& key = m_keys[m_index];
            size_t bytes = (key.size() + 1) * sizeof(wchar_t);
            LPOLESTR copy = (LPOLESTR)CoTaskMemAlloc(bytes);
            if (!copy) {
                for (ULONG i = 0; i < fetched; i++) CoTaskMemFree(rgelt[i]);
                return E_OUTOFMEMORY;
            }
            memcpy(copy, key.c_str(), bytes);
            rgelt[fetched++] = copy;
            m_index++;
        }
        if (pceltFetched) *pceltFetched = fetched;
        return (fetched == celt) ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP Skip(ULONG celt) override {
        size_t avail = m_keys.size() - m_index;
        if (celt > avail) {
            m_index = m_keys.size();
            return S_FALSE;
        }
        m_index += celt;
        return S_OK;
    }

    IFACEMETHODIMP Reset() override {
        m_index = 0;
        return S_OK;
    }

    IFACEMETHODIMP Clone(IEnumString** ppenum) override {
        if (!ppenum) return E_POINTER;
        *ppenum = nullptr;
        CStarEnumString* clone = new (std::nothrow) CStarEnumString(m_keys);
        if (!clone) return E_OUTOFMEMORY;
        clone->m_index = m_index;
        *ppenum = clone;
        return S_OK;
    }
};

} // namespace

// ============================================================================
// CStarWicMetadataQueryReader
// ============================================================================
CStarWicMetadataQueryReader::CStarWicMetadataQueryReader(
    const std::vector<std::pair<std::wstring, std::wstring>>& entries,
    const std::vector<uint8_t>& exifBlob,
    const std::vector<uint8_t>& xmpBlob,
    const std::vector<uint8_t>& iccBlob,
    const GUID& containerFormat,
    const std::wstring& location)
    : m_cRef(1), m_containerFormat(containerFormat), m_location(location) {
    DllAddRef();
    for (const auto& e : entries) {
        if (!e.first.empty()) m_entries[e.first] = e.second;
    }
    if (!exifBlob.empty()) m_blobs[kExifKey] = exifBlob;
    if (!xmpBlob.empty()) m_blobs[kXmpKey] = xmpBlob;
    if (!iccBlob.empty()) m_blobs[kIccKey] = iccBlob;
}

CStarWicMetadataQueryReader::~CStarWicMetadataQueryReader() {
    DllRelease();
}

void CStarWicMetadataQueryReader::SetEntry(const std::wstring& name,
                                           const std::wstring& value) {
    if (!name.empty()) m_entries[name] = value;
}

void CStarWicMetadataQueryReader::SetBlob(const std::wstring& canonicalName,
                                          std::vector<uint8_t> data) {
    if (data.empty())
        m_blobs.erase(canonicalName);
    else
        m_blobs[canonicalName] = std::move(data);
}

IFACEMETHODIMP CStarWicMetadataQueryReader::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IWICMetadataQueryReader)) {
        *ppv = static_cast<IWICMetadataQueryReader*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CStarWicMetadataQueryReader::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG) CStarWicMetadataQueryReader::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarWicMetadataQueryReader::GetContainerFormat(GUID* pguidContainerFormat) {
    if (!pguidContainerFormat) return E_INVALIDARG;
    *pguidContainerFormat = m_containerFormat;
    return S_OK;
}

IFACEMETHODIMP CStarWicMetadataQueryReader::GetLocation(UINT cchMaxLength,
                                                        WCHAR* wzNamespace,
                                                        UINT* pcchActualLength) {
    UINT needed = (UINT)m_location.size() + 1; // including NUL
    if (pcchActualLength) *pcchActualLength = needed;
    if (!wzNamespace) return S_OK; // length query
    if (cchMaxLength < needed) return WINCODEC_ERR_INSUFFICIENTBUFFER;
    memcpy(wzNamespace, m_location.c_str(), needed * sizeof(wchar_t));
    return S_OK;
}

const std::vector<uint8_t>* CStarWicMetadataQueryReader::FindBlob(
    const std::wstring& name) const {
    if (const wchar_t* canonical = CanonicalBlobKey(name)) {
        auto it = m_blobs.find(canonical);
        if (it != m_blobs.end()) return &it->second;
        return nullptr;
    }
    auto it = m_blobs.find(name); // blob stored under a custom canonical name
    return (it != m_blobs.end()) ? &it->second : nullptr;
}

const std::wstring* CStarWicMetadataQueryReader::FindEntry(
    const std::wstring& name) const {
    auto it = m_entries.find(name);
    if (it != m_entries.end()) return &it->second;
    // Leading-'/'-insensitive: "Title" <-> "/Title"
    std::wstring alt = (!name.empty() && name[0] == L'/') ? name.substr(1) : (L"/" + name);
    it = m_entries.find(alt);
    if (it != m_entries.end()) return &it->second;
    // Case-insensitive fallback (WIC names are nominally case-sensitive,
    // but extractors vary; an exact hit above always wins).
    const std::wstring lowered = LowerWide(name);
    const std::wstring loweredAlt = LowerWide(alt);
    for (const auto& kv : m_entries) {
        std::wstring key = LowerWide(kv.first);
        if (key == lowered || key == loweredAlt) return &kv.second;
    }
    return nullptr;
}

IFACEMETHODIMP CStarWicMetadataQueryReader::GetMetadataByName(LPCWSTR wzName,
                                                              PROPVARIANT* pvarValue) {
    if (!wzName || !pvarValue) return E_INVALIDARG;
    PropVariantInit(pvarValue);

    // Raw blobs first for their canonical/alias names, so an extractor that
    // also stored e.g. a string "XMP" entry cannot shadow the real payload.
    if (const std::vector<uint8_t>* blob = FindBlob(wzName)) {
        pvarValue->vt = VT_BLOB;
        pvarValue->blob.cbSize = (ULONG)blob->size();
        pvarValue->blob.pBlobData = nullptr;
        if (!blob->empty()) {
            pvarValue->blob.pBlobData = (BYTE*)CoTaskMemAlloc(blob->size());
            if (!pvarValue->blob.pBlobData) {
                PropVariantInit(pvarValue);
                return E_OUTOFMEMORY;
            }
            memcpy(pvarValue->blob.pBlobData, blob->data(), blob->size());
        }
        return S_OK;
    }

    if (const std::wstring* value = FindEntry(wzName)) {
        size_t bytes = (value->size() + 1) * sizeof(wchar_t);
        LPWSTR copy = (LPWSTR)CoTaskMemAlloc(bytes);
        if (!copy) return E_OUTOFMEMORY;
        memcpy(copy, value->c_str(), bytes);
        pvarValue->vt = VT_LPWSTR;
        pvarValue->pwszVal = copy;
        return S_OK;
    }

    return WINCODEC_ERR_PROPERTYNOTFOUND;
}

IFACEMETHODIMP CStarWicMetadataQueryReader::GetEnumerator(IEnumString** ppIEnumString) {
    if (!ppIEnumString) return E_INVALIDARG;
    *ppIEnumString = nullptr;
    std::vector<std::wstring> keys;
    keys.reserve(m_entries.size() + m_blobs.size());
    for (const auto& kv : m_entries) keys.push_back(kv.first);
    for (const auto& kv : m_blobs) keys.push_back(kv.first);
    CStarEnumString* enumerator = new (std::nothrow) CStarEnumString(std::move(keys));
    if (!enumerator) return E_OUTOFMEMORY;
    *ppIEnumString = enumerator;
    return S_OK;
}

IWICMetadataQueryReader* CreateStarWicMetadataReader(
    const std::vector<std::pair<std::wstring, std::wstring>>& entries,
    const std::vector<uint8_t>& exifBlob,
    const std::vector<uint8_t>& xmpBlob,
    const std::vector<uint8_t>& iccBlob) {
    return new (std::nothrow)
        CStarWicMetadataQueryReader(entries, exifBlob, xmpBlob, iccBlob);
}
