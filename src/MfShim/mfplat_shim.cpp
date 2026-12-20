// StarPlayer app-local mfplat.dll replacement (subset). See
// README-MF-SHIM.md for the supported/unsupported list matching mfplat.def.
//
// Build: mfplat_shim.cpp + mfshim_common.cpp + ../MftPerCodec.cpp
// (-DSTAR_MFT_PERCODEC_NO_MFTREGISTER so the family table is shared with
// StarPlayerShellExt without importing MFTRegister from the real mfplat),
// linked against FFmpeg + ole32/kernel32 only.
#include "mfshim_common.h"
#include "../MftPerCodec.h"

#include <algorithm>
#include <cstring>

using namespace shim;

namespace {
// Generic StarPlayer MFT CLSIDs (StarPlayerGUIDs.h, xx in the
// {9B4E2A11-7C3F-4D88-A612-3E91F0B4C8xx} family).
const CLSID kClsidGenericVideoDecoder =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6,0x12,0x3e,0x91,0xf0,0xb4,0xc8,0x07} };
const CLSID kClsidGenericAudioDecoder =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6,0x12,0x3e,0x91,0xf0,0xb4,0xc8,0x08} };
const CLSID kClsidVideoEncoder =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6,0x12,0x3e,0x91,0xf0,0xb4,0xc8,0x0c} };
const CLSID kClsidAudioEncoder =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6,0x12,0x3e,0x91,0xf0,0xb4,0xc8,0x0d} };
const CLSID kClsidVideoProcessor =
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6,0x12,0x3e,0x91,0xf0,0xb4,0xc8,0x0e} };

bool TypeMatches(const MFT_REGISTER_TYPE_INFO* filter, REFGUID major,
                 const GUID* subtypes, int subtypeCount) {
    if (!filter) return true;
    if (!IsEqualGUID(filter->guidMajorType, GUID_NULL) &&
        !IsEqualGUID(filter->guidMajorType, major))
        return false;
    if (IsEqualGUID(filter->guidSubtype, GUID_NULL)) return true;
    for (int i = 0; i < subtypeCount; i++)
        if (IsEqualGUID(subtypes[i], filter->guidSubtype)) return true;
    return false;
}
bool TypeMatchesList(const MFT_REGISTER_TYPE_INFO* filter,
                     const std::vector<MFT_REGISTER_TYPE_INFO>& types) {
    if (!filter) return true;
    for (const auto& t : types) {
        if ((IsEqualGUID(filter->guidMajorType, GUID_NULL) ||
             IsEqualGUID(filter->guidMajorType, t.guidMajorType)) &&
            (IsEqualGUID(filter->guidSubtype, GUID_NULL) ||
             IsEqualGUID(filter->guidSubtype, t.guidSubtype)))
            return true;
    }
    return types.empty();
}
} // namespace

extern "C" {

STDAPI MFStartup(ULONG Version, DWORD dwFlags) {
    return ShimStartup(Version, dwFlags);
}
STDAPI MFShutdown(void) { return ShimShutdown(); }
STDAPI MFLockPlatform(void) { return ShimStartup(MF_VERSION, MFSTARTUP_LITE); }
STDAPI MFUnlockPlatform(void) { return ShimShutdown(); }

STDAPI MFCreateAttributes(IMFAttributes** ppMFAttributes, UINT32 /*cInitialSize*/) {
    return CreateAttributes(ppMFAttributes);
}
STDAPI MFCreateMediaType(IMFMediaType** ppMFType) {
    return CreateMediaType(ppMFType);
}
STDAPI MFCreateSample(IMFSample** ppIMFSample) {
    return CreateSample(ppIMFSample);
}
STDAPI MFCreateMemoryBuffer(DWORD cbMaxLength, IMFMediaBuffer** ppBuffer) {
    return CreateMemoryBuffer(cbMaxLength, 0, ppBuffer);
}
STDAPI MFCreateAlignedMemoryBuffer(DWORD cbMaxLength, DWORD cbAligment,
                                   IMFMediaBuffer** ppBuffer) {
    // Alignment is honored trivially: std::vector storage is at least
    // 16-byte aligned on x64; larger alignment requests are not padded.
    return CreateMemoryBuffer(cbMaxLength, cbAligment, ppBuffer);
}
STDAPI MFCreate2DMediaBuffer(DWORD dwWidth, DWORD dwHeight, DWORD dwFourCC,
                             BOOL fBottomUp, IMFMediaBuffer** ppBuffer) {
    return Create2DBuffer(dwWidth, dwHeight, dwFourCC, fBottomUp, ppBuffer);
}
STDAPI MFCreateMediaBufferFromMediaType(IMFMediaType* pMediaType,
                                        LONGLONG /*llDuration*/,
                                        DWORD dwMinLength, DWORD dwMinAlignment,
                                        IMFMediaBuffer** ppBuffer) {
    if (!pMediaType || !ppBuffer) return E_POINTER;
    *ppBuffer = nullptr;
    DWORD size = dwMinLength;
    UINT32 sampleSize = 0;
    if (SUCCEEDED(pMediaType->GetUINT32(MF_MT_SAMPLE_SIZE, &sampleSize)) &&
        sampleSize > size)
        size = sampleSize;
    if (size == 0) {
        GUID subtype = GUID_NULL;
        UINT64 frameSize = 0;
        if (SUCCEEDED(pMediaType->GetGUID(MF_MT_SUBTYPE, &subtype)) &&
            SUCCEEDED(pMediaType->GetUINT64(MF_MT_FRAME_SIZE, &frameSize)) &&
            (frameSize >> 32) > 0) {
            UINT32 imageSize = 0;
            if (SUCCEEDED(CalculateImageSize(subtype, (UINT32)(frameSize >> 32),
                                             (UINT32)(frameSize & 0xFFFFFFFF),
                                             &imageSize)))
                size = imageSize;
        }
    }
    if (size == 0) {
        // Audio: one second of PCM/Float at the type's rate/channels.
        UINT32 rate = 0, channels = 0, bits = 0;
        pMediaType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        pMediaType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        pMediaType->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        if (rate && channels)
            size = rate * channels * (bits ? bits / 8 : 2);
    }
    if (size == 0) return MF_E_INVALIDMEDIATYPE;
    return CreateMemoryBuffer(size, dwMinAlignment, ppBuffer);
}
STDAPI MFCreateDXGISurfaceBuffer(REFIID /*riid*/, IUnknown* /*punkSurface*/,
                                 UINT /*uSubresourceIndex*/,
                                 BOOL /*fBottomUpWhenLinear*/,
                                 IMFMediaBuffer** ppBuffer) {
    if (ppBuffer) *ppBuffer = nullptr;
    return E_NOTIMPL; // no D3D/DXVA in the shim (honest stub, see README)
}
STDAPI MFCreateMediaEventQueue(IMFMediaEventQueue** ppMediaEventQueue) {
    return CreateEventQueue(ppMediaEventQueue);
}
STDAPI MFCreateAsyncResult(IUnknown* punkObject, IMFAsyncCallback* pCallback,
                           IUnknown* punkState, IMFAsyncResult** ppAsyncResult) {
    return CreateAsyncResult(punkObject, pCallback, punkState, ppAsyncResult);
}
STDAPI MFInvokeCallback(IMFAsyncResult* pAsyncResult) {
    return InvokeCallback(pAsyncResult);
}
STDAPI MFGetStrideForBitmapInfoHeader(DWORD format, DWORD dwWidth, LONG* pStride) {
    return GetStrideForBitmapInfoHeader(format, dwWidth, pStride);
}
STDAPI MFCalculateImageSize(REFGUID guidSubtype, UINT32 unWidth, UINT32 unHeight,
                            UINT32* pcbImageSize) {
    return CalculateImageSize(guidSubtype, unWidth, unHeight, pcbImageSize);
}

// ---- Byte streams ----------------------------------------------------------
STDAPI MFCreateMFByteStreamOnStream(IStream* pStream, IMFByteStream** ppByteStream) {
    if (!pStream || !ppByteStream) return E_POINTER;
    *ppByteStream = new CByteStream(pStream);
    return S_OK;
}
STDAPI MFCreateMFByteStreamOnStreamEx(IUnknown* punkStream, IMFByteStream** ppByteStream) {
    if (!punkStream || !ppByteStream) return E_POINTER;
    *ppByteStream = nullptr;
    ComPtr<IStream> stream;
    HRESULT hr = punkStream->QueryInterface(
        IID_IStream, (void**)stream.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return hr;
    *ppByteStream = new CByteStream(stream.Get());
    return S_OK;
}
STDAPI MFCreateMFByteStreamWrapper(IMFByteStream* pStream, IMFByteStream** ppStreamWrapper) {
    if (!pStream || !ppStreamWrapper) return E_POINTER;
    // The real wrapper adds buffering/length tracking over a stream whose
    // length is unknown. Shim byte streams already report length when the
    // backing file/IStream does, so the stream is returned as-is.
    *ppStreamWrapper = pStream;
    (*ppStreamWrapper)->AddRef();
    return S_OK;
}

namespace {
HRESULT CreateFileByteStream(MF_FILE_ACCESSMODE accessMode, MF_FILE_OPENMODE openMode,
                             MF_FILE_FLAGS flags, const wchar_t* path,
                             bool deleteOnClose, IMFByteStream** ppByteStream) {
    if (!path || !ppByteStream) return E_POINTER;
    *ppByteStream = nullptr;
    DWORD desiredAccess = 0;
    bool readable = false, writable = false;
    switch (accessMode) {
    case MF_ACCESSMODE_READ: desiredAccess = GENERIC_READ; readable = true; break;
    case MF_ACCESSMODE_WRITE: desiredAccess = GENERIC_WRITE; writable = true; break;
    case MF_ACCESSMODE_READWRITE:
        desiredAccess = GENERIC_READ | GENERIC_WRITE;
        readable = writable = true;
        break;
    default: return E_INVALIDARG;
    }
    DWORD disposition = OPEN_EXISTING;
    switch (openMode) {
    case MF_OPENMODE_FAIL_IF_NOT_EXIST: disposition = OPEN_EXISTING; break;
    case MF_OPENMODE_FAIL_IF_EXIST: disposition = CREATE_NEW; break;
    case MF_OPENMODE_RESET_IF_EXIST: disposition = CREATE_ALWAYS; break;
    case MF_OPENMODE_APPEND_IF_EXIST: disposition = OPEN_ALWAYS; break;
    case MF_OPENMODE_DELETE_IF_EXIST: disposition = TRUNCATE_EXISTING; break;
    default: return E_INVALIDARG;
    }
    DWORD share = FILE_SHARE_READ |
                  ((flags & MF_FILEFLAGS_ALLOW_WRITE_SHARING) ? FILE_SHARE_WRITE : 0);
    DWORD fileFlags = FILE_ATTRIBUTE_NORMAL;
    if (flags & MF_FILEFLAGS_NOBUFFERING) fileFlags |= FILE_FLAG_NO_BUFFERING;
    if (deleteOnClose) fileFlags |= FILE_FLAG_DELETE_ON_CLOSE;
    HANDLE file = CreateFileW(path, desiredAccess, share, nullptr, disposition,
                              fileFlags, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    if (openMode == MF_OPENMODE_APPEND_IF_EXIST)
        SetFilePointer(file, 0, nullptr, FILE_END);
    *ppByteStream = new CByteStream(file, readable, writable);
    return S_OK;
}
} // namespace

STDAPI MFCreateFile(MF_FILE_ACCESSMODE AccessMode, MF_FILE_OPENMODE OpenMode,
                    MF_FILE_FLAGS fFlags, LPCWSTR pwszFileURL,
                    IMFByteStream** ppIByteStream) {
    std::wstring path = pwszFileURL ? pwszFileURL : L"";
    if (path.rfind(L"file:///", 0) == 0) path = path.substr(8);
    else if (path.rfind(L"file://", 0) == 0) path = path.substr(7);
    return CreateFileByteStream(AccessMode, OpenMode, fFlags, path.c_str(),
                                false, ppIByteStream);
}
STDAPI MFCreateTempFile(MF_FILE_ACCESSMODE AccessMode, MF_FILE_OPENMODE OpenMode,
                        MF_FILE_FLAGS fFlags, IMFByteStream** ppIByteStream) {
    wchar_t tempDir[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tempDir))
        return HRESULT_FROM_WIN32(GetLastError());
    wchar_t tempFile[MAX_PATH];
    if (!GetTempFileNameW(tempDir, L"mfs", 0, tempFile))
        return HRESULT_FROM_WIN32(GetLastError());
    // GetTempFileName created the file; reopen with delete-on-close so it
    // disappears when the byte stream closes (real MFCreateTempFile does).
    return CreateFileByteStream(AccessMode,
                                OpenMode == MF_OPENMODE_FAIL_IF_EXIST
                                    ? MF_OPENMODE_RESET_IF_EXIST : OpenMode,
                                fFlags, tempFile, true, ppIByteStream);
}

// ---- MFT registration (in-process) + enumeration ---------------------------
// In the shim, MFTRegister records the MFT in this process's local registry
// (like MFTRegisterLocal) instead of the system registry: an app-local
// mfplat must not write system MFT registrations, and MFTEnumEx below is
// what applications in this process will actually query.
STDAPI MFTRegister(CLSID clsidMFT, GUID guidCategory, LPWSTR pszName,
                   UINT32 Flags, UINT32 cInputTypes,
                   MFT_REGISTER_TYPE_INFO* pInputTypes, UINT32 cOutputTypes,
                   MFT_REGISTER_TYPE_INFO* pOutputTypes,
                   IMFAttributes* /*pAttributes*/) {
    std::lock_guard<std::mutex> lock_(LocalMftLock());
    auto& locals = LocalMfts();
    locals.erase(std::remove_if(locals.begin(), locals.end(),
                                [&](const LocalMft& m) {
                                    return m.hasClsid &&
                                           IsEqualGUID(m.clsid, clsidMFT);
                                }),
                 locals.end());
    LocalMft entry;
    entry.category = guidCategory;
    entry.name = pszName ? pszName : L"";
    entry.flags = Flags;
    entry.clsid = clsidMFT;
    entry.hasClsid = true;
    if (pInputTypes) entry.inputTypes.assign(pInputTypes, pInputTypes + cInputTypes);
    if (pOutputTypes) entry.outputTypes.assign(pOutputTypes, pOutputTypes + cOutputTypes);
    locals.push_back(std::move(entry));
    return S_OK;
}
STDAPI MFTUnregister(CLSID clsidMFT) {
    std::lock_guard<std::mutex> lock_(LocalMftLock());
    auto& locals = LocalMfts();
    size_t before = locals.size();
    locals.erase(std::remove_if(locals.begin(), locals.end(),
                                [&](const LocalMft& m) {
                                    return m.hasClsid &&
                                           IsEqualGUID(m.clsid, clsidMFT);
                                }),
                 locals.end());
    return locals.size() != before ? S_OK : MF_E_INVALIDREQUEST;
}
STDAPI MFTRegisterLocal(IClassFactory* pClassFactory, REFGUID guidCategory,
                        LPCWSTR pszName, UINT32 Flags, UINT32 cInputTypes,
                        const MFT_REGISTER_TYPE_INFO* pInputTypes,
                        UINT32 cOutputTypes,
                        const MFT_REGISTER_TYPE_INFO* pOutputTypes) {
    if (!pClassFactory) return E_POINTER;
    std::lock_guard<std::mutex> lock_(LocalMftLock());
    LocalMft entry;
    entry.category = guidCategory;
    entry.name = pszName ? pszName : L"";
    entry.flags = Flags;
    entry.factory = ComPtr<IClassFactory>(pClassFactory);
    entry.factory->AddRef();
    if (pInputTypes) entry.inputTypes.assign(pInputTypes, pInputTypes + cInputTypes);
    if (pOutputTypes) entry.outputTypes.assign(pOutputTypes, pOutputTypes + cOutputTypes);
    LocalMfts().push_back(std::move(entry));
    return S_OK;
}
STDAPI MFTRegisterLocalByCLSID(REFCLSID clsidMFT, REFGUID guidCategory,
                               LPCWSTR pszName, UINT32 Flags, UINT32 cInputTypes,
                               const MFT_REGISTER_TYPE_INFO* pInputTypes,
                               UINT32 cOutputTypes,
                               const MFT_REGISTER_TYPE_INFO* pOutputTypes) {
    std::lock_guard<std::mutex> lock_(LocalMftLock());
    LocalMft entry;
    entry.category = guidCategory;
    entry.name = pszName ? pszName : L"";
    entry.flags = Flags;
    entry.clsid = clsidMFT;
    entry.hasClsid = true;
    if (pInputTypes) entry.inputTypes.assign(pInputTypes, pInputTypes + cInputTypes);
    if (pOutputTypes) entry.outputTypes.assign(pOutputTypes, pOutputTypes + cOutputTypes);
    LocalMfts().push_back(std::move(entry));
    return S_OK;
}
STDAPI MFTUnregisterLocal(IClassFactory* pClassFactory) {
    if (!pClassFactory) return E_POINTER;
    std::lock_guard<std::mutex> lock_(LocalMftLock());
    auto& locals = LocalMfts();
    size_t before = locals.size();
    locals.erase(std::remove_if(locals.begin(), locals.end(),
                                [&](const LocalMft& m) {
                                    return m.factory.Get() == pClassFactory;
                                }),
                 locals.end());
    return locals.size() != before ? S_OK : MF_E_INVALIDREQUEST;
}
STDAPI MFTUnregisterLocalByCLSID(CLSID clsidMFT) {
    return MFTUnregister(clsidMFT);
}

STDAPI MFTEnumEx(GUID guidCategory, UINT32 Flags,
                 const MFT_REGISTER_TYPE_INFO* pInputType,
                 const MFT_REGISTER_TYPE_INFO* pOutputType,
                 IMFActivate*** pppMFTActivate, UINT32* pnumMFTActivate) {
    if (!pppMFTActivate || !pnumMFTActivate) return E_POINTER;
    *pppMFTActivate = nullptr;
    *pnumMFTActivate = 0;
    // Star MFTs are synchronous in-process transforms. If the caller asks
    // only for async/hardware/field-of-use/transcode-only MFTs, none match.
    const UINT32 kKindMask = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT |
                             MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_FIELDOFUSE |
                             MFT_ENUM_FLAG_TRANSCODE_ONLY;
    if ((Flags & kKindMask) && !(Flags & MFT_ENUM_FLAG_SYNCMFT) &&
        !(Flags & MFT_ENUM_FLAG_LOCALMFT))
        return S_OK;

    std::vector<ComPtr<IMFActivate>> results;
    auto addActivate = [&](IClassFactory* factory, const CLSID* clsid,
                           const wchar_t* name) {
        ComPtr<CActivate> activate(new CActivate(factory, clsid, name));
        ComPtr<IMFActivate> iface(activate.Get());
        iface->AddRef();
        results.push_back(iface);
    };

    bool videoDecoder = IsEqualGUID(guidCategory, MFT_CATEGORY_VIDEO_DECODER) != FALSE;
    bool audioDecoder = IsEqualGUID(guidCategory, MFT_CATEGORY_AUDIO_DECODER) != FALSE;
    bool videoEncoder = IsEqualGUID(guidCategory, MFT_CATEGORY_VIDEO_ENCODER) != FALSE;
    bool audioEncoder = IsEqualGUID(guidCategory, MFT_CATEGORY_AUDIO_ENCODER) != FALSE;
    bool videoProcessor = IsEqualGUID(guidCategory, MFT_CATEGORY_VIDEO_PROCESSOR) != FALSE;

    if (videoDecoder || audioDecoder) {
        std::vector<std::wstring> disabled = StarLoadDisabledMftKeys();
        auto isDisabled = [&](const wchar_t* key) {
            for (const auto& d : disabled)
                if (_wcsicmp(d.c_str(), key) == 0) return true;
            return false;
        };
        const GUID kVideoOut[] = { MFVideoFormat_NV12, MFVideoFormat_RGB32 };
        const GUID kAudioOut[] = { MFAudioFormat_Float, MFAudioFormat_PCM };
        int familyCount = 0;
        const StarMftFamily* families = StarMftFamilies(familyCount);
        bool genericMatches = true;
        for (int i = 0; i < familyCount; i++) {
            const StarMftFamily& fam = families[i];
            if (fam.video != videoDecoder) continue;
            GUID major = fam.video ? MFMediaType_Video : MFMediaType_Audio;
            if (!TypeMatches(pInputType, major, fam.subtypes, fam.subtypeCount) ||
                !TypeMatches(pOutputType, major,
                             fam.video ? kVideoOut : kAudioOut, 2))
                continue;
            if (isDisabled(fam.key) || !StarMftFamilyAvailable(fam)) continue;
            addActivate(nullptr, &fam.clsid, fam.name);
        }
        // Generic decoder also matches when any family subtype matches.
        if (pInputType && !IsEqualGUID(pInputType->guidSubtype, GUID_NULL)) {
            genericMatches = false;
            for (int i = 0; i < familyCount && !genericMatches; i++) {
                const StarMftFamily& fam = families[i];
                if (fam.video != videoDecoder) continue;
                GUID major = fam.video ? MFMediaType_Video : MFMediaType_Audio;
                genericMatches =
                    TypeMatches(pInputType, major, fam.subtypes, fam.subtypeCount);
            }
        }
        if (genericMatches &&
            TypeMatches(pOutputType,
                        videoDecoder ? MFMediaType_Video : MFMediaType_Audio,
                        videoDecoder ? kVideoOut : kAudioOut, 2)) {
            addActivate(nullptr,
                        videoDecoder ? &kClsidGenericVideoDecoder
                                     : &kClsidGenericAudioDecoder,
                        videoDecoder
                            ? L"StarPlayer Universal FFmpeg Video Decoder MFT"
                            : L"StarPlayer Universal FFmpeg Audio Decoder MFT");
        }
    } else if (videoEncoder || audioEncoder || videoProcessor) {
        // Generic Star encoders/processor. Their exact output subtype list
        // lives in MftEncoder.cpp (ShellExt); enumeration accepts any
        // output filter and lets ActivateObject/SetOutputType decide.
        const GUID kVideoIn[] = { MFVideoFormat_NV12, MFVideoFormat_RGB32 };
        const GUID kAudioIn[] = { MFAudioFormat_Float, MFAudioFormat_PCM };
        bool inputOk = true;
        if (videoEncoder || videoProcessor)
            inputOk = TypeMatches(pInputType, MFMediaType_Video, kVideoIn, 2);
        else
            inputOk = TypeMatches(pInputType, MFMediaType_Audio, kAudioIn, 2);
        if (inputOk) {
            if (videoEncoder)
                addActivate(nullptr, &kClsidVideoEncoder,
                            L"StarPlayer Universal FFmpeg Video Encoder MFT");
            else if (audioEncoder)
                addActivate(nullptr, &kClsidAudioEncoder,
                            L"StarPlayer Universal FFmpeg Audio Encoder MFT");
            else
                addActivate(nullptr, &kClsidVideoProcessor,
                            L"StarPlayer FFmpeg Video Processor MFT");
        }
    }

    // Locally registered MFTs (MFTRegisterLocal / shim MFTRegister).
    {
        std::lock_guard<std::mutex> lock_(LocalMftLock());
        for (const auto& local : LocalMfts()) {
            if (!IsEqualGUID(local.category, guidCategory)) continue;
            if (!TypeMatchesList(pInputType, local.inputTypes) ||
                !TypeMatchesList(pOutputType, local.outputTypes))
                continue;
            // Skip duplicates of the built-in Star entries above.
            bool duplicate = false;
            if (local.hasClsid) {
                for (auto& existing : results) {
                    GUID existingClsid = GUID_NULL;
                    if (SUCCEEDED(existing->GetGUID(MFT_TRANSFORM_CLSID_Attribute,
                                                    &existingClsid)) &&
                        IsEqualGUID(existingClsid, local.clsid)) {
                        duplicate = true;
                        break;
                    }
                }
            }
            if (duplicate) continue;
            addActivate(local.factory.Get(),
                        local.hasClsid ? &local.clsid : nullptr,
                        local.name.c_str());
        }
    }

    if (results.empty()) return S_OK;
    IMFActivate** array = (IMFActivate**)CoTaskMemAlloc(
        results.size() * sizeof(IMFActivate*));
    if (!array) return E_OUTOFMEMORY;
    for (size_t i = 0; i < results.size(); i++)
        array[i] = results[i].Detach();
    *pppMFTActivate = array;
    *pnumMFTActivate = (UINT32)results.size();
    return S_OK;
}

STDAPI MFGetMFTMerit(IUnknown* pMFT, UINT32 /*cbVerifier*/,
                     const BYTE* /*verifier*/, DWORD* merit) {
    if (!pMFT || !merit) return E_POINTER;
    // The shim performs no signature verification; report merit 0
    // (unverified) rather than claiming a check happened.
    *merit = 0;
    return S_OK;
}

} // extern "C"
