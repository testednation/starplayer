#pragma once
#include "Common.h"
#include <wincodec.h>
#include "WicMetadataEmbed.h"

// ============================================================================
// StarPlayer Native Windows Imaging Component (WIC) FFmpeg Bitmap Encoder
// ============================================================================
// One COM class (CLSID_StarPlayerWicEncoder, defined in StarPlayerGUIDs.h)
// encodes every format below through FFmpeg; the output format is selected by
// container GUID (SetContainerFormat / SetFormatByName), because a single
// CLSID cannot tell WIC which container CreateEncoder() was asked for.
// Until a per-container registration scheme exists, direct callers must
// select the format themselves; the default is GUID_ContainerFormatStarFFmpeg,
// which encodes PNG.
//
//   name   container GUID                         FFmpeg muxer / encoder(s)
//   -----  -------------------------------------  --------------------------
//   png    GUID_ContainerFormatPng   (stock)      image2 / png
//   jpeg   GUID_ContainerFormatJpeg  (stock)      image2 / mjpeg
//   bmp    GUID_ContainerFormatBmp   (stock)      image2 / bmp
//   gif    GUID_ContainerFormatGif   (stock)      gif    / gif   (multi-frame)
//   tiff   GUID_ContainerFormatTiff  (stock)      image2 / tiff
//   webp   GUID_ContainerFormatStarWebP           webp   / libwebp, webp
//                                                 (libwebp_anim if multi)
//   avif   GUID_ContainerFormatStarAvif           avif   / libaom-av1,
//                                                 libsvtav1, librav1e (multi)
//   heic   GUID_ContainerFormatStarHeic           heif   / libx265   (multi)
//   jxl    GUID_ContainerFormatStarJxl            image2 / libjxl
//                                                 (libjxl_anim if multi)
//   qoi    GUID_ContainerFormatStarQoi            image2 / qoi
//   tga    GUID_ContainerFormatStarTga            image2 / tga
//   exr    GUID_ContainerFormatStarExr            image2 / exr
//   dpx    GUID_ContainerFormatStarDpx            image2 / dpx
//   (also GUID_ContainerFormatStarFFmpeg -> png; GUID_ContainerFormatWmp is
//    recognised but unsupported: FFmpeg has no JPEG XR encoder.)
//
// A format is only claimed when avcodec_find_encoder_by_name() finds one of
// its encoders (and av_guess_format() its muxer) at runtime in the FFmpeg
// build actually loaded; Commit() fails cleanly with
// WINCODEC_ERR_UNSUPPORTEDOPERATION otherwise. Use
// StarWicEncoderFormatAvailable() to probe before offering a format.
// ============================================================================

// Defined in StarPlayerGUIDs.h (parent adds it next to CLSID_StarPlayerWicDecoder).
extern const CLSID CLSID_StarPlayerWicEncoder;

// Non-stock container GUIDs, base {9B4E2A11-7C3F-4D88-A612-3E91F0B4C8xx}:
//   xx=10 WebP   xx=11 AVIF   xx=12 HEIC   xx=13 JPEG XL
//   xx=14 QOI    xx=15 TGA    xx=16 OpenEXR xx=17 DPX
//   xx=18..1F reserved for future StarPlayer containers.
inline constexpr GUID GUID_ContainerFormatStarWebP = // {9B4E2A11-7C3F-4D88-A612-3E91F0B4C810}
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x10}};
inline constexpr GUID GUID_ContainerFormatStarAvif = // {9B4E2A11-7C3F-4D88-A612-3E91F0B4C811}
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x11}};
inline constexpr GUID GUID_ContainerFormatStarHeic = // {9B4E2A11-7C3F-4D88-A612-3E91F0B4C812}
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x12}};
inline constexpr GUID GUID_ContainerFormatStarJxl = // {9B4E2A11-7C3F-4D88-A612-3E91F0B4C813}
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x13}};
inline constexpr GUID GUID_ContainerFormatStarQoi = // {9B4E2A11-7C3F-4D88-A612-3E91F0B4C814}
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x14}};
inline constexpr GUID GUID_ContainerFormatStarTga = // {9B4E2A11-7C3F-4D88-A612-3E91F0B4C815}
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x15}};
inline constexpr GUID GUID_ContainerFormatStarExr = // {9B4E2A11-7C3F-4D88-A612-3E91F0B4C816}
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x16}};
inline constexpr GUID GUID_ContainerFormatStarDpx = // {9B4E2A11-7C3F-4D88-A612-3E91F0B4C817}
    {0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, 0x17}};

// Public format table row (name -> container GUID mapping).
struct StarWicFormatInfo {
    const char* name;          // "png", "jpeg", ... (see table above)
    GUID containerFormat;      // stock GUID or GUID_ContainerFormatStar*
    const char* extension;     // "png", "jpg", ...
    const char* muxerName;     // FFmpeg output format name
    const char* primaryEncoderName; // first-choice FFmpeg encoder name
    bool supportsMultipleFrames;
};

// All encodable format rows (13). The returned table is static; do not free.
const StarWicFormatInfo* StarWicEncoderFormats(size_t* pCount);
// Name (case-insensitive; aliases jpg/tif/heif/jpegxl/jfif accepted) -> GUID.
bool StarWicContainerFormatForName(const char* name, GUID* pContainerFormat);
// Container GUID -> table row, or nullptr (StarFFmpeg resolves to the png row).
const StarWicFormatInfo* StarWicFormatForContainer(const GUID& containerFormat);
// Runtime probe: true only if this FFmpeg build has an encoder + muxer for it.
bool StarWicEncoderFormatAvailable(const GUID& containerFormat);
bool StarWicEncoderFormatAvailableByName(const char* name);

// Encoder options honoured from the CreateNewFrame property bag
// (ImageQuality VT_R4 0..1, Lossless VT_BOOL, CompressionQuality VT_R4 0..1).
// Animation (multi-frame formats, currently JXL via libjxl_anim): per-frame
// FrameDelay / Delay / FrameDuration / Duration in milliseconds (numeric),
// and LoopCount / AnimationLoopCount (0 = loop forever; read from any
// frame). The same names are honoured as frame/encoder metadata tags.
// Note: FFmpeg's libjxl_anim derives each frame's duration from the next
// frame's PTS, so the final frame repeats the previous frame's delay.
struct StarWicEncodeOptions {
    float imageQuality = -1.0f;       // <0 = unset (encoder default)
    float compressionQuality = -1.0f; // <0 = unset
    bool lossless = false;
    bool hasLossless = false;
    int frameDelayMs = -1;            // <0 = unset (default 100 ms)
    int loopCount = -1;               // <0 = unset
};

class CStarWicFrameEncode : public IWICBitmapFrameEncode {
private:
    LONG m_cRef;
    UINT m_width = 0;
    UINT m_height = 0;
    double m_dpiX = 96.0;
    double m_dpiY = 96.0;
    GUID m_pixelFormat = GUID_WICPixelFormat32bppBGRA;
    UINT m_bytesPerPixel = 4;
    UINT m_linesWritten = 0;
    bool m_committed = false;
    std::vector<uint8_t> m_pixels; // top-down, packed rows in m_pixelFormat
    ComPtr<IPropertyBag2> m_optionsBag;
    StarWicEncodeOptions m_options;
    StarMetadataBlobs m_metadata; // v2.8.0 via GetMetadataQueryWriter
public:
    StarMetadataBlobs& MetadataBlobs() { return m_metadata; }
private:

    HRESULT ReadOptionsBag();

public:
    CStarWicFrameEncode();
    ~CStarWicFrameEncode();

    // Accessors for CStarWicEncoder::Commit (not WIC interface methods).
    UINT Width() const { return m_width; }
    UINT Height() const { return m_height; }
    double DpiX() const { return m_dpiX; }
    double DpiY() const { return m_dpiY; }
    bool IsComplete() const {
        return m_width > 0 && m_height > 0 && m_linesWritten == m_height;
    }
    bool IsCommitted() const { return m_committed; }
    const StarWicEncodeOptions& Options() const { return m_options; }
    HRESULT RefreshOptions() { return ReadOptionsBag(); }
    // Normalised top-down 32bpp BGRA copy of the frame (stride = width*4).
    bool CopyBgra(std::vector<uint8_t>* pBgra) const;

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IWICBitmapFrameEncode
    IFACEMETHODIMP Initialize(IPropertyBag2* pIEncoderOptions) override;
    IFACEMETHODIMP SetSize(UINT uiWidth, UINT uiHeight) override;
    IFACEMETHODIMP SetResolution(double dpiX, double dpiY) override;
    IFACEMETHODIMP SetPixelFormat(WICPixelFormatGUID* pPixelFormat) override;
    IFACEMETHODIMP SetColorContexts(UINT cCount, IWICColorContext** ppIColorContext) override;
    IFACEMETHODIMP SetPalette(IWICPalette* pIPalette) override;
    IFACEMETHODIMP SetThumbnail(IWICBitmapSource* pIThumbnail) override;
    IFACEMETHODIMP WritePixels(UINT lineCount, UINT cbStride, UINT cbBufferSize,
                               BYTE* pbPixels) override;
    IFACEMETHODIMP WriteSource(IWICBitmapSource* pIBitmapSource, WICRect* prc) override;
    IFACEMETHODIMP Commit() override;
    IFACEMETHODIMP GetMetadataQueryWriter(IWICMetadataQueryWriter** ppIMetadataQueryWriter) override;
};

class CStarWicEncoder : public IWICBitmapEncoder {
private:
    LONG m_cRef;
    std::mutex m_lock;
    ComPtr<IStream> m_stream;
    GUID m_containerFormat = GUID_ContainerFormatStarFFmpeg; // encodes PNG
    bool m_committed = false;
    std::vector<ComPtr<CStarWicFrameEncode>> m_frames;
    StarMetadataBlobs m_metadata; // v2.8.0 via GetMetadataQueryWriter
public:
    StarMetadataBlobs& MetadataBlobs() { return m_metadata; }
private:

    HRESULT EncodeToMemory(std::vector<uint8_t>* pOut);

public:
    CStarWicEncoder();
    explicit CStarWicEncoder(const GUID& containerFormat);
    explicit CStarWicEncoder(const char* formatName); // e.g. "webp"; unknown -> png default
    ~CStarWicEncoder();

    // Format selection (not WIC interface methods; see header comment).
    // Call before Commit; frames already created are kept. Unknown/Wmp GUIDs
    // return WINCODEC_ERR_UNSUPPORTEDOPERATION and leave the format unchanged.
    HRESULT SetContainerFormat(const GUID& containerFormat);
    HRESULT SetFormatByName(const char* formatName);
    static const StarWicFormatInfo* Formats(size_t* pCount) {
        return StarWicEncoderFormats(pCount);
    }
    static bool ContainerFormatForName(const char* name, GUID* pGuid) {
        return StarWicContainerFormatForName(name, pGuid);
    }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IWICBitmapEncoder
    IFACEMETHODIMP Initialize(IStream* pIStream, WICBitmapEncoderCacheOption cacheOption) override;
    IFACEMETHODIMP GetContainerFormat(GUID* pguidContainerFormat) override;
    IFACEMETHODIMP GetEncoderInfo(IWICBitmapEncoderInfo** ppIEncoderInfo) override;
    IFACEMETHODIMP SetColorContexts(UINT cCount, IWICColorContext** ppIColorContext) override;
    IFACEMETHODIMP SetPalette(IWICPalette* pIPalette) override;
    IFACEMETHODIMP SetThumbnail(IWICBitmapSource* pIThumbnail) override;
    IFACEMETHODIMP SetPreview(IWICBitmapSource* pIPreview) override;
    IFACEMETHODIMP CreateNewFrame(IWICBitmapFrameEncode** ppIFrameEncode,
                                  IPropertyBag2** ppIEncoderOptions) override;
    IFACEMETHODIMP Commit() override;
    IFACEMETHODIMP GetMetadataQueryWriter(IWICMetadataQueryWriter** ppIMetadataQueryWriter) override;
};
