#pragma once
#include "Common.h"
#include <wincodec.h>
#include <map>
#include <utility>

// ============================================================================
// StarPlayer WIC metadata query reader (IWICMetadataQueryReader)
// ============================================================================
// In-memory reader backing the StarPlayer WIC decoder (and any other caller
// that has already extracted metadata). It serves:
//   * string entries  -- exact keys such as L"Title", L"Artist",
//                        L"System.Photo.CameraModel", L"/app1/ifd/exif/{ushort=271}"
//                        (whatever key the extractor stored; lookup is exact
//                        first, then leading-'/'-insensitive, then
//                        case-insensitive), returned as VT_LPWSTR;
//   * raw blobs       -- EXIF / XMP / ICC payloads, returned as VT_BLOB under
//                        these canonical keys (aliases in parentheses):
//                          EXIF: L"/app1/ifd/exif"  (L"/exif", L"EXIF")
//                          XMP:  L"/xmp"            (L"XMP",
//                                L"http://ns.adobe.com/xap/1.0/")
//                          ICC:  L"/icc"            (L"ICC", L"/app2/icc")
// Full WIC query-path parsing (e.g. walking into an EXIF IFD by
// "/app1/ifd/exif/{ushort=36867}") is NOT done here: such a name only resolves
// if the extractor stored an entry under that exact key. Unknown names return
// WINCODEC_ERR_PROPERTYNOTFOUND. All PROPVARIANT payloads are CoTaskMemAlloc'd,
// so callers release them with PropVariantClear() as usual.
// ============================================================================

class CStarWicMetadataQueryReader : public IWICMetadataQueryReader {
private:
    LONG m_cRef;
    GUID m_containerFormat;
    std::wstring m_location;
    std::map<std::wstring, std::wstring> m_entries;
    std::map<std::wstring, std::vector<uint8_t>> m_blobs; // canonical key -> data

    const std::vector<uint8_t>* FindBlob(const std::wstring& name) const;
    const std::wstring* FindEntry(const std::wstring& name) const;

public:
    CStarWicMetadataQueryReader(
        const std::vector<std::pair<std::wstring, std::wstring>>& entries,
        const std::vector<uint8_t>& exifBlob = {},
        const std::vector<uint8_t>& xmpBlob = {},
        const std::vector<uint8_t>& iccBlob = {},
        const GUID& containerFormat = GUID_ContainerFormatStarFFmpeg,
        const std::wstring& location = L"");
    ~CStarWicMetadataQueryReader();

    // Extra (non-WIC) mutators for extractors building a reader incrementally.
    void SetEntry(const std::wstring& name, const std::wstring& value);
    void SetBlob(const std::wstring& canonicalName, std::vector<uint8_t> data);
    void SetContainerFormat(const GUID& containerFormat) { m_containerFormat = containerFormat; }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IWICMetadataQueryReader
    IFACEMETHODIMP GetContainerFormat(GUID* pguidContainerFormat) override;
    IFACEMETHODIMP GetLocation(UINT cchMaxLength, WCHAR* wzNamespace,
                               UINT* pcchActualLength) override;
    IFACEMETHODIMP GetMetadataByName(LPCWSTR wzName, PROPVARIANT* pvarValue) override;
    IFACEMETHODIMP GetEnumerator(IEnumString** ppIEnumString) override;
};

// Creates a reader with reference count 1 (caller owns it / Releases it).
// Returns nullptr only on allocation failure. Empty blobs are not stored,
// so their keys neither enumerate nor resolve.
IWICMetadataQueryReader* CreateStarWicMetadataReader(
    const std::vector<std::pair<std::wstring, std::wstring>>& entries,
    const std::vector<uint8_t>& exifBlob,
    const std::vector<uint8_t>& xmpBlob,
    const std::vector<uint8_t>& iccBlob);
