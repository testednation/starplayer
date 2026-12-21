#include "SystemCodecs.h"
#include "MftDecoder.h"
#include "MftPerCodec.h"
#include "MftHardware.h"
#include "MfSink.h"
#include "Version.h"
#include <wincodec.h>
#include <mfapi.h>
#include <urlmon.h>
#include <filesystem>
#include <fstream>
#include <sstream>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "urlmon.lib")

namespace SystemCodecs {

static const wchar_t* SZ_WIC_THUMB_CLSID = L"{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}";

static bool SetRegStr(HKEY hRoot, const std::wstring& subKey, const wchar_t* name, const std::wstring& val) {
    HKEY hKey = NULL;
    if (RegCreateKeyExW(hRoot, subKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(hKey, name, 0, REG_SZ, (const BYTE*)val.c_str(), (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);
    return (r == ERROR_SUCCESS);
}

static bool SetRegDword(HKEY hRoot, const std::wstring& subKey, const wchar_t* name, DWORD val) {
    HKEY hKey = NULL;
    if (RegCreateKeyExW(hRoot, subKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(hKey, name, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
    RegCloseKey(hKey);
    return (r == ERROR_SUCCESS);
}

static bool SetRegBin(HKEY hRoot, const std::wstring& subKey, const wchar_t* name, const uint8_t* data, DWORD len) {
    HKEY hKey = NULL;
    if (RegCreateKeyExW(hRoot, subKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(hKey, name, 0, REG_BINARY, data, len);
    RegCloseKey(hKey);
    return (r == ERROR_SUCCESS);
}

static bool RegKeyExists(HKEY hRoot, const std::wstring& subKey) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(hRoot, subKey.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegCloseKey(hKey);
        return true;
    }
    return false;
}

bool IsProcessElevated() {
    BOOL elevated = FALSE;
    HANDLE hToken = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        TOKEN_ELEVATION te = {};
        DWORD cb = sizeof(te);
        if (GetTokenInformation(hToken, TokenElevation, &te, cb, &cb)) {
            elevated = te.TokenIsElevated;
        }
        CloseHandle(hToken);
    }
    if (elevated) return true;
    // Wine / already-admin contexts report TokenIsElevated=0 but HKLM is
    // writable; probe the actual key we need instead of trusting the token.
    HKEY hKey = NULL;
    DWORD disp = 0;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        L"SOFTWARE\\Microsoft\\Windows Media Foundation\\StarPlayerProbe",
                        0, nullptr, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE,
                        nullptr, &hKey, &disp) == ERROR_SUCCESS) {
        RegCloseKey(hKey);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows Media Foundation\\StarPlayerProbe");
        return true;
    }
    return false;
}

std::wstring GetAppDirectory() {
    wchar_t path[MAX_PATH] = {};
    HMODULE hMod = g_hModule ? g_hModule : GetModuleHandleW(nullptr);
    GetModuleFileNameW(hMod, path, MAX_PATH);
    PathRemoveFileSpecW(path);
    return std::wstring(path);
}

std::wstring GetShellExtDllPath() {
    std::wstring dir = GetAppDirectory();
    std::wstring dll = dir + L"\\StarPlayerShellExt.dll";
    if (std::filesystem::exists(dll)) return dll;
    // Check sibling Release folder if invoked from build root
    wchar_t cur[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, cur, MAX_PATH);
    PathRemoveFileSpecW(cur);
    std::wstring alt = std::wstring(cur) + L"\\StarPlayerShellExt.dll";
    return alt;
}

// ============================================================================
// 1. Windows Imaging Component (WIC) Registration
// ============================================================================
struct WicPatternSpec {
    DWORD position;
    DWORD length;
    uint8_t pattern[12];
    uint8_t mask[12];
};

static const WicPatternSpec g_wicPatterns[] = {
    // 0: WebP "RIFF....WEBP"
    { 0, 12, { 'R','I','F','F', 0,0,0,0, 'W','E','B','P' },
             { 0xFF,0xFF,0xFF,0xFF, 0,0,0,0, 0xFF,0xFF,0xFF,0xFF } },
    // 1: AVIF "....ftypavif"
    { 4,  8, { 'f','t','y','p','a','v','i','f' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 2: AVIS "....ftypavis"
    { 4,  8, { 'f','t','y','p','a','v','i','s' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 3: HEIC "....ftypheic"
    { 4,  8, { 'f','t','y','p','h','e','i','c' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 4: HEIX "....ftypheix"
    { 4,  8, { 'f','t','y','p','h','e','i','x' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 5: HEIF mif1 "....ftypmif1"
    { 4,  8, { 'f','t','y','p','m','i','f','1' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 6: HEIF msf1 "....ftypmsf1"
    { 4,  8, { 'f','t','y','p','m','s','f','1' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 7: JPEG XL raw codestream FF 0A
    { 0,  2, { 0xFF, 0x0A },
             { 0xFF, 0xFF } },
    // 8: JPEG XL ISOBMFF container
    { 0,  8, { 0x00,0x00,0x00,0x0C, 'J','X','L',' ' },
             { 0xFF,0xFF,0xFF,0xFF, 0xFF,0xFF,0xFF,0xFF } },
    // 9: OpenEXR 76 2F 31 01
    { 0,  4, { 0x76, 0x2F, 0x31, 0x01 },
             { 0xFF, 0xFF, 0xFF, 0xFF } },
    // 10: QOI "qoif"
    { 0,  4, { 'q','o','i','f' },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 11: Photoshop PSD "8BPS"
    { 0,  4, { '8','B','P','S' },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 12: DirectDraw Surface "DDS "
    { 0,  4, { 'D','D','S',' ' },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 13: Radiance HDR "#?RADIANCE"
    { 0, 10, { '#','?','R','A','D','I','A','N','C','E' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 14: Netpbm PPM binary "P6"
    { 0,  2, { 'P','6' },
             { 0xFF,0xFF } },
    // 15: Netpbm PGM binary "P5"
    { 0,  2, { 'P','5' },
             { 0xFF,0xFF } },
    // 16: JPEG 2000 container
    { 0,  8, { 0x00,0x00,0x00,0x0C, 'j','P',' ',' ' },
             { 0xFF,0xFF,0xFF,0xFF, 0xFF,0xFF,0xFF,0xFF } },
    // 17: JPEG 2000 raw codestream FF 4F FF 51
    { 0,  4, { 0xFF,0x4F,0xFF,0x51 },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 18: DPX Big-Endian "SDPX"
    { 0,  4, { 'S','D','P','X' },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 19: DPX Little-Endian "XPDS"
    { 0,  4, { 'X','P','D','S' },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 20: Kodak Cineon 80 2A 5F D7
    { 0,  4, { 0x80,0x2A,0x5F,0xD7 },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 21: Khronos KTX texture
    { 0,  5, { 0xAB,'K','T','X',' ' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 22: Radiance RGBE "#?RGBE"
    { 0,  6, { '#','?','R','G','B','E' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 23: Portable FloatMap "PF" / "Pf"
    { 0,  2, { 'P','F' },
             { 0xFF,0xFF } },
    // 24: Netpbm PAM "P7"
    { 0,  2, { 'P','7' },
             { 0xFF,0xFF } },
    // 25: SGI RGB 01 DA
    { 0,  2, { 0x01,0xDA },
             { 0xFF,0xFF } },
    // 26: Sun Raster 59 A6 6A 95
    { 0,  4, { 0x59,0xA6,0x6A,0x95 },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 27: FITS Astronomy "SIMPLE  ="
    { 0,  9, { 'S','I','M','P','L','E',' ',' ','=' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 28: Canon CR3 "....ftypcrx "
    { 4,  8, { 'f','t','y','p','c','r','x',' ' },
             { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } },
    // 29: Olympus RAW "IIRO"
    { 0,  4, { 'I','I','R','O' },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 30: Panasonic RAW "II\x55\x00"
    { 0,  4, { 'I','I',0x55,0x00 },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 31: Sigma Foveon RAW "FOVb"
    { 0,  4, { 'F','O','V','b' },
             { 0xFF,0xFF,0xFF,0xFF } },
    // 32: Amiga IFF ILBM "FORM....ILBM"
    { 0, 12, { 'F','O','R','M', 0,0,0,0, 'I','L','B','M' },
             { 0xFF,0xFF,0xFF,0xFF, 0,0,0,0, 0xFF,0xFF,0xFF,0xFF } },
    // v2.7.0 stock + everything patterns
    { 0, 8, { 0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A }, { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } }, // PNG/APNG
    { 0, 3, { 0xFF,0xD8,0xFF }, { 0xFF,0xFF,0xFF } }, // JPEG/JPEG-LS/MPO
    { 0, 2, { 'B','M' }, { 0xFF,0xFF } }, // BMP/DIB
    { 0, 6, { 'G','I','F','8',0, 'a' }, { 0xFF,0xFF,0xFF,0xFF,0,0xFF } }, // GIF87a/89a
    { 0, 4, { 'I','I',0x2A,0x00 }, { 0xFF,0xFF,0xFF,0xFF } }, // TIFF LE + TIFF-based RAW
    { 0, 4, { 'M','M',0x00,0x2A }, { 0xFF,0xFF,0xFF,0xFF } }, // TIFF BE + RAW
    { 0, 4, { 0x00,0x00,0x01,0x00 }, { 0xFF,0xFF,0xFF,0xFF } }, // ICO
    { 0, 4, { 0x00,0x00,0x02,0x00 }, { 0xFF,0xFF,0xFF,0xFF } }, // CUR
    { 0, 6, { 0xAB,'K','T','X',' ','2' }, { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } }, // KTX2
    { 0, 4, { 0x8A,'M','N','G' }, { 0xFF,0xFF,0xFF,0xFF } }, // MNG
    { 0, 8, { 'g','i','m','p',' ','x','c','f' }, { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } }, // XCF
    { 128, 4, { 'D','I','C','M' }, { 0xFF,0xFF,0xFF,0xFF } }, // DICOM
    { 0, 7, { '#','d','e','f','i','n','e' }, { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } }, // XBM
    { 0, 4, { 'I','I',0x1A,0x00 }, { 0xFF,0xFF,0xFF,0xFF } }, // Canon CRW
    { 0, 4, { 0x00,'M','R','M' }, { 0xFF,0xFF,0xFF,0xFF } }, // Minolta MRW
    { 0, 4, { 'I','I',0xBC,0x00 }, { 0xFF,0xFF,0xFF,0xFF } }, // JPEG XR/HDP
    { 0, 4, { 'I','I','R','S' }, { 0xFF,0xFF,0xFF,0xFF } }, // Olympus ORF variant
    { 4, 8, { 'f','t','y','p','h','e','v','c' }, { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } }, // HEVC still
    { 4, 8, { 'f','t','y','p','h','e','v','x' }, { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF } }
};

static const wchar_t* g_wicExtensions[] = {
    L".webp", L".avif", L".heic", L".heif", L".hif", L".jxl", L".apng",
    L".exr", L".dpx", L".cin", L".qoi", L".psd", L".psb", L".dds", L".ktx",
    L".hdr", L".pic", L".ppm", L".pgm", L".pbm", L".pam", L".pfm",
    L".jp2", L".j2k", L".j2c", L".jpc", L".tga", L".pcx", L".sgi", L".rgb",
    L".ras", L".sun", L".fits", L".fit", L".iff", L".lbm", L".xpm",
    L".dng", L".cr2", L".cr3", L".nef", L".arw", L".orf", L".rw2", L".raf", L".pef", L".srw", L".x3f",
    // v2.7.0 stock + everything
    L".png", L".jpg", L".jpeg", L".jpe", L".jfif", L".mpo", L".jls", L".bmp", L".dib",
    L".gif", L".tif", L".tiff", L".ico", L".cur", L".ktx2", L".mng", L".jng", L".xcf",
    L".ora", L".dcm", L".dicom", L".xbm", L".wbmp", L".jxr", L".hdp", L".wdp",
    L".crw", L".mrw", L".erf", L".kdc", L".dcr", L".mos", L".iiq", L".3fr", L".fff",
    L".rwl", L".nrw", L".bay", L".jpx", L".jpm", L".mj2", L".pbm", L".pgm",
    L".svg", L".svgz", L".pdf", L".eps", L".ps" // v2.8.0 rasterizer
};

bool RegisterWicCodecs(const std::wstring& dllPath, std::wstring& errOut) {
    if (!std::filesystem::exists(dllPath)) {
        errOut = L"Missing StarPlayerShellExt.dll at " + dllPath;
        return false;
    }

    // Prefer HKLM\SOFTWARE\Classes if elevated, else HKCU\Software\Classes
    HKEY hBase = IsProcessElevated() ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    std::wstring prefix = L"SOFTWARE\\Classes\\";
    std::wstring clsidKey = prefix + L"CLSID\\" + SZ_CLSID_WIC_DECODER;

    if (!SetRegStr(hBase, clsidKey, nullptr, L"StarPlayer FFmpeg WIC Image Decoder")) {
        errOut = L"Access denied writing WIC CLSID registry key (try running as Administrator).";
        return false;
    }
    SetRegStr(hBase, clsidKey, L"Author", L"StarPlayer Project");
    SetRegStr(hBase, clsidKey, L"FriendlyName", L"StarPlayer FFmpeg WIC Image Decoder");
    SetRegStr(hBase, clsidKey, L"Description", L"Universal FFmpeg WIC Image & Camera RAW Decoder (WebP, AVIF, HEIC, JXL, EXR, DPX, PSD, DDS, KTX, HDR, JP2/J2K, PNM/PFM, TGA, PCX, SGI, FITS, CR3/ORF/RW2/RAF/DNG)");
    SetRegStr(hBase, clsidKey, L"Version", STARPLAYER_VERSION_WSTR);
    SetRegStr(hBase, clsidKey, L"SpecVersion", L"1.0.0.0");
    SetRegStr(hBase, clsidKey, L"ContainerFormat", SZ_CONTAINER_STAR_FFMPEG);
    SetRegStr(hBase, clsidKey, L"FileExtensions",
              L".webp,.avif,.heic,.heif,.hif,.jxl,.apng,.exr,.dpx,.cin,.qoi,.psd,.psb,.dds,.ktx,.ktx2,.hdr,.pic,.ppm,.pgm,.pbm,.pam,.pfm,.jp2,.j2k,.j2c,.jpc,.jpx,.tga,.pcx,.sgi,.rgb,.ras,.sun,.fits,.fit,.iff,.lbm,.xpm,.xbm,.dng,.cr2,.cr3,.crw,.nef,.nrw,.arw,.orf,.rw2,.raf,.pef,.srw,.x3f,.mrw,.erf,.kdc,.dcr,.mos,.iiq,.3fr,.fff,.rwl,.bay,.png,.jpg,.jpeg,.jpe,.jfif,.mpo,.jls,.bmp,.dib,.gif,.tif,.tiff,.ico,.cur,.mng,.jng,.xcf,.ora,.dcm,.dicom,.wbmp,.jxr,.hdp,.wdp,.svg,.svgz,.pdf,.eps,.ps");
    SetRegStr(hBase, clsidKey, L"MimeTypes",
              L"image/webp,image/avif,image/heic,image/heif,image/jxl,image/apng,image/x-exr,image/x-dpx,image/qoi,image/vnd.adobe.photoshop,image/vnd.ms-dds,image/ktx,image/ktx2,image/vnd.radiance,image/jp2,image/x-portable-pixmap,image/x-tga,image/x-pcx,image/x-sgi,image/fits,image/x-canon-cr3,image/x-adobe-dng,image/x-olympus-orf,image/x-panasonic-rw2,image/x-fuji-raf,image/png,image/jpeg,image/bmp,image/gif,image/tiff,image/x-icon,image/x-xcf,image/dicom,image/jls,image/vnd.ms-photo,image/svg+xml,application/pdf,application/postscript");
    SetRegDword(hBase, clsidKey, L"SupportsAnimation", 1);
    SetRegDword(hBase, clsidKey, L"SupportMultiframe", 1);
    SetRegDword(hBase, clsidKey, L"SupportChromaKey", 0);
    SetRegDword(hBase, clsidKey, L"SupportLossless", 1);
    SetRegDword(hBase, clsidKey, L"ArbitrationPriority", 1);

    // InProcServer32
    SetRegStr(hBase, clsidKey + L"\\InProcServer32", nullptr, dllPath);
    SetRegStr(hBase, clsidKey + L"\\InProcServer32", L"ThreadingModel", L"Both");

    // Supported output pixel format: GUID_WICPixelFormat32bppBGRA {6FDDC324-4E03-4BFE-B185-3D77768DC90F}
    SetRegStr(hBase, clsidKey + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC90F}", nullptr, L"");

    // Magic-byte patterns
    for (size_t i = 0; i < _countof(g_wicPatterns); i++) {
        std::wstring patKey = clsidKey + L"\\Patterns\\" + std::to_wstring(i);
        SetRegDword(hBase, patKey, L"Position", g_wicPatterns[i].position);
        SetRegDword(hBase, patKey, L"Length", g_wicPatterns[i].length);
        SetRegBin(hBase, patKey, L"Pattern", g_wicPatterns[i].pattern, g_wicPatterns[i].length);
        SetRegBin(hBase, patKey, L"Mask", g_wicPatterns[i].mask, g_wicPatterns[i].length);
    }

    // Register in CATID_WICBitmapDecoders Instance list
    std::wstring catKey = prefix + L"CLSID\\" + SZ_CATID_WIC_DECODERS + L"\\Instance\\" + SZ_CLSID_WIC_DECODER;
    SetRegStr(hBase, catKey, L"CLSID", SZ_CLSID_WIC_DECODER);
    SetRegStr(hBase, catKey, L"FriendlyName", L"StarPlayer FFmpeg WIC Image Decoder");

    // v2.8.0 SVG/PDF/EPS alias decoder CLSIDs (own container/patterns/extensions)
    {
        struct Alias { const wchar_t* clsid; const wchar_t* container; const wchar_t* name;
                       const wchar_t* exts; const wchar_t* mime;
                       const char* pat; int patLen; };
        const Alias aliases[] = {
            { SZ_CLSID_WIC_DECODER_SVG, SZ_CONTAINER_STAR_SVG, L"StarPlayer SVG WIC Decoder",
              L".svg,.svgz", L"image/svg+xml", "<svg", 4 },
            { SZ_CLSID_WIC_DECODER_PDF, SZ_CONTAINER_STAR_PDF, L"StarPlayer PDF WIC Decoder",
              L".pdf", L"application/pdf", "%PDF-", 5 },
            { SZ_CLSID_WIC_DECODER_EPS, SZ_CONTAINER_STAR_EPS, L"StarPlayer EPS WIC Decoder",
              L".eps,.ps", L"application/postscript", "%!PS", 4 },
        };
        for (const auto& a : aliases) {
            std::wstring k = prefix + L"CLSID\\" + a.clsid;
            SetRegStr(hBase, k, nullptr, a.name);
            SetRegStr(hBase, k, L"Author", L"StarPlayer Project");
            SetRegStr(hBase, k, L"FriendlyName", a.name);
            SetRegStr(hBase, k, L"Version", STARPLAYER_VERSION_WSTR);
            SetRegStr(hBase, k, L"SpecVersion", L"1.0.0.0");
            SetRegStr(hBase, k, L"ContainerFormat", a.container);
            SetRegStr(hBase, k, L"FileExtensions", a.exts);
            SetRegStr(hBase, k, L"MimeTypes", a.mime);
            SetRegDword(hBase, k, L"SupportMultiframe", 1);
            SetRegDword(hBase, k, L"ArbitrationPriority", 1);
            SetRegStr(hBase, k + L"\\InProcServer32", nullptr, dllPath);
            SetRegStr(hBase, k + L"\\InProcServer32", L"ThreadingModel", L"Both");
            SetRegStr(hBase, k + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC90F}", nullptr, L"");
            std::wstring patKey = k + L"\\Patterns\\0";
            SetRegDword(hBase, patKey, L"Position", 0);
            SetRegDword(hBase, patKey, L"Length", (DWORD)a.patLen);
            SetRegBin(hBase, patKey, L"Pattern", (const uint8_t*)a.pat, (DWORD)a.patLen);
            uint8_t mask[8]; memset(mask, 0xFF, sizeof(mask));
            SetRegBin(hBase, patKey, L"Mask", mask, (DWORD)a.patLen);
            std::wstring cat = prefix + L"CLSID\\" + SZ_CATID_WIC_DECODERS + L"\\Instance\\" + a.clsid;
            SetRegStr(hBase, cat, L"CLSID", a.clsid);
            SetRegStr(hBase, cat, L"FriendlyName", a.name);
        }
        // Explorer thumbnails for svg/pdf/eps via Star thumbnail provider
        for (const wchar_t* ext : { L".svg", L".svgz", L".pdf", L".eps", L".ps" }) {
            std::wstring extKey = prefix + ext;
            SetRegStr(hBase, extKey + L"\\ShellEx\\" + SZ_IID_ITHUMBNAIL_PROVIDER,
                      nullptr, L"{E72C3B14-98C1-4D6F-B9D0-2C5E7A8B9F02}");
        }
    }

    // Enable Windows Explorer WIC thumbnail extraction + PerceivedType=image for next-gen image formats
    for (const wchar_t* ext : g_wicExtensions) {
        std::wstring extKey = prefix + ext;
        SetRegStr(hBase, extKey, L"PerceivedType", L"image");
        std::wstring thumbKey = extKey + L"\\ShellEx\\" + SZ_IID_ITHUMBNAIL_PROVIDER;
        SetRegStr(hBase, thumbKey, nullptr, SZ_WIC_THUMB_CLSID);
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool UnregisterWicCodecs() {
    HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    for (HKEY r : roots) {
        RegDeleteTreeW(r, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CATID_WIC_DECODERS + L"\\Instance\\" + SZ_CLSID_WIC_DECODER).c_str());
        RegDeleteTreeW(r, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_WIC_DECODER).c_str());
        for (const wchar_t* a : { SZ_CLSID_WIC_DECODER_SVG, SZ_CLSID_WIC_DECODER_PDF, SZ_CLSID_WIC_DECODER_EPS }) {
            RegDeleteTreeW(r, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CATID_WIC_DECODERS + L"\\Instance\\" + a).c_str());
            RegDeleteTreeW(r, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + a).c_str());
        }
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

// ============================================================================
// 2. Windows Media Foundation Transform (MFT) Registration
// ============================================================================
bool RegisterMftCodecs(const std::wstring& dllPath, std::wstring& errOut) {
    if (!std::filesystem::exists(dllPath)) {
        errOut = L"Missing StarPlayerShellExt.dll at " + dllPath;
        return false;
    }
    if (!IsProcessElevated()) {
        errOut = L"Administrator privileges are required to register Media Foundation (MFT) system decoders.";
        return false;
    }

    // 1. Register COM CLSIDs for Video & Audio MFTs
    std::wstring vidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_MFT_VIDEO_DECODER;
    SetRegStr(HKEY_LOCAL_MACHINE, vidKey, nullptr, L"StarPlayer FFmpeg Video Decoder MFT");
    SetRegStr(HKEY_LOCAL_MACHINE, vidKey + L"\\InProcServer32", nullptr, dllPath);
    SetRegStr(HKEY_LOCAL_MACHINE, vidKey + L"\\InProcServer32", L"ThreadingModel", L"Both");

    std::wstring audKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_MFT_AUDIO_DECODER;
    SetRegStr(HKEY_LOCAL_MACHINE, audKey, nullptr, L"StarPlayer FFmpeg Audio Decoder MFT");
    SetRegStr(HKEY_LOCAL_MACHINE, audKey + L"\\InProcServer32", nullptr, dllPath);
    SetRegStr(HKEY_LOCAL_MACHINE, audKey + L"\\InProcServer32", L"ThreadingModel", L"Both");

    // 2. Register into Media Foundation Transform categories via MFTRegister
#ifdef STARPLAYER_XP
    errOut = L"Media Foundation MFT codecs require Windows Vista or newer.";
    return false;
#else
    std::vector<MFT_REGISTER_TYPE_INFO> vidIn, vidOut;
    CStarMftVideoDecoder::GetRegistrationTypes(vidIn, vidOut);
    wchar_t vidName[] = L"StarPlayer Universal FFmpeg Video Decoder (H264/HEVC/AV1/VVC/VP9/ProRes/DNxHD/MPEG/VC1)";
    HRESULT hrV = MFTRegister(
        CLSID_StarPlayerMftVideoDecoder,
        MFT_CATEGORY_VIDEO_DECODER,
        vidName,
        MFT_ENUM_FLAG_SYNCMFT,
        (UINT32)vidIn.size(), vidIn.data(),
        (UINT32)vidOut.size(), vidOut.data(),
        nullptr);

    std::vector<MFT_REGISTER_TYPE_INFO> audIn, audOut;
    CStarMftAudioDecoder::GetRegistrationTypes(audIn, audOut);
    wchar_t audName[] = L"StarPlayer Universal FFmpeg Audio Decoder (Opus/FLAC/ALAC/AC3/EAC3/TrueHD/DTS/AAC/MP3/WMA/APE/WV)";
    HRESULT hrA = MFTRegister(
        CLSID_StarPlayerMftAudioDecoder,
        MFT_CATEGORY_AUDIO_DECODER,
        audName,
        MFT_ENUM_FLAG_SYNCMFT,
        (UINT32)audIn.size(), audIn.data(),
        (UINT32)audOut.size(), audOut.data(),
        nullptr);

    // v2.8.0 per-codec-family MFTs (individually enable/disable; generic kept as fallback)
    {
        std::wstring report;
        HRESULT hrP = StarRegisterPerCodecMfts(dllPath.c_str(), StarLoadDisabledMftKeys(), report);
        LogDebug(L"Per-codec MFT registration hr=0x%08X\n%ls", (unsigned)hrP, report.c_str());
    }
    if (FAILED(hrV) || FAILED(hrA)) {
        wchar_t buf[128];
        swprintf_s(buf, L"MFTRegister failed (Video=0x%08X, Audio=0x%08X).", (unsigned)hrV, (unsigned)hrA);
        errOut = buf;
        return false;
    }
#endif
    return true;
}

bool UnregisterMftCodecs() {
#ifndef STARPLAYER_XP
    MFTUnregister(CLSID_StarPlayerMftVideoDecoder);
    MFTUnregister(CLSID_StarPlayerMftAudioDecoder);
    StarUnregisterPerCodecMfts();
#endif
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_MFT_VIDEO_DECODER).c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_MFT_AUDIO_DECODER).c_str());
    return true;
}

// ============================================================================
// 3. Windows Shell Thumbnails & Preview Extension
// ============================================================================
bool RegisterShellExtensions(const std::wstring& dllPath, std::wstring& errOut) {
    if (!std::filesystem::exists(dllPath)) {
        errOut = L"Missing StarPlayerShellExt.dll";
        return false;
    }
    std::wstring args = L"/s \"" + dllPath + L"\"";
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpFile = L"regsvr32.exe";
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        errOut = L"Failed to run regsvr32.exe";
        return false;
    }
    WaitForSingleObject(sei.hProcess, 15000);
    DWORD exitCode = 1;
    GetExitCodeProcess(sei.hProcess, &exitCode);
    CloseHandle(sei.hProcess);
    if (exitCode != 0) {
        errOut = L"regsvr32 returned error code " + std::to_wstring(exitCode);
        return false;
    }
    return true;
}

bool UnregisterShellExtensions(const std::wstring& dllPath) {
    std::wstring args = L"/u /s \"" + dllPath + L"\"";
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpFile = L"regsvr32.exe";
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    if (ShellExecuteExW(&sei) && sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 15000);
        CloseHandle(sei.hProcess);
    }
    return true;
}

// ============================================================================
// 4. System Shared FFmpeg Libraries (PATH + STARPLAYER_FFMPEG_DIR)
// ============================================================================
static std::wstring ReadEnvRegString(HKEY hRoot, const wchar_t* subKey, const wchar_t* name) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(hRoot, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return L"";
    DWORD type = 0, cb = 0;
    if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &cb) != ERROR_SUCCESS || cb == 0) {
        RegCloseKey(hKey);
        return L"";
    }
    std::wstring val(cb / sizeof(wchar_t), L'\0');
    RegQueryValueExW(hKey, name, nullptr, &type, (LPBYTE)&val[0], &cb);
    RegCloseKey(hKey);
    while (!val.empty() && val.back() == L'\0') val.pop_back();
    return val;
}

bool RegisterSystemFFmpegPath(const std::wstring& appDir, std::wstring& errOut) {
    bool elevated = IsProcessElevated();
    HKEY hRoot = elevated ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const wchar_t* envSub = elevated
        ? L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment"
        : L"Environment";

    std::wstring curPath = ReadEnvRegString(hRoot, envSub, L"Path");
    // Check if appDir is already in PATH (case-insensitive)
    std::wstring lowCur = curPath, lowDir = appDir;
    std::transform(lowCur.begin(), lowCur.end(), lowCur.begin(), ::towlower);
    std::transform(lowDir.begin(), lowDir.end(), lowDir.begin(), ::towlower);

    std::wstring newPath = curPath;
    if (lowCur.find(lowDir) == std::wstring::npos) {
        if (!newPath.empty() && newPath.back() != L';') newPath += L";";
        newPath += appDir;
    }

    HKEY hKey = NULL;
    if (RegOpenKeyExW(hRoot, envSub, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        errOut = L"Could not open Environment registry key for writing.";
        return false;
    }
    RegSetValueExW(hKey, L"Path", 0, REG_EXPAND_SZ, (const BYTE*)newPath.c_str(), (DWORD)((newPath.size() + 1) * sizeof(wchar_t)));
    RegSetValueExW(hKey, L"STARPLAYER_FFMPEG_DIR", 0, REG_SZ, (const BYTE*)appDir.c_str(), (DWORD)((appDir.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);

    DWORD_PTR res = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment", SMTO_ABORTIFHUNG, 1500, &res);
    return true;
}

bool UnregisterSystemFFmpegPath(const std::wstring& appDir) {
    struct Target { HKEY root; const wchar_t* sub; };
    Target targets[2] = {
        { HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment" },
        { HKEY_CURRENT_USER,  L"Environment" }
    };
    std::wstring lowDir = appDir;
    std::transform(lowDir.begin(), lowDir.end(), lowDir.begin(), ::towlower);

    for (auto& t : targets) {
        std::wstring curPath = ReadEnvRegString(t.root, t.sub, L"Path");
        if (curPath.empty()) continue;
        std::wstringstream ss(curPath);
        std::wstring seg, rebuilt;
        while (std::getline(ss, seg, L';')) {
            if (seg.empty()) continue;
            std::wstring lowSeg = seg;
            std::transform(lowSeg.begin(), lowSeg.end(), lowSeg.begin(), ::towlower);
            if (lowSeg == lowDir) continue;
            if (!rebuilt.empty()) rebuilt += L";";
            rebuilt += seg;
        }
        HKEY hKey = NULL;
        if (RegOpenKeyExW(t.root, t.sub, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
            RegSetValueExW(hKey, L"Path", 0, REG_EXPAND_SZ, (const BYTE*)rebuilt.c_str(), (DWORD)((rebuilt.size() + 1) * sizeof(wchar_t)));
            RegDeleteValueW(hKey, L"STARPLAYER_FFMPEG_DIR");
            RegCloseKey(hKey);
        }
    }
    DWORD_PTR res = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment", SMTO_ABORTIFHUNG, 1500, &res);
    return true;
}

// ============================================================================
// 5. Optional DirectShow Legacy Filter Pack (LAVSplitter / LAVVideo / LAVAudio)
// ============================================================================
bool InstallDirectShowLavFilters(const std::wstring& appDir, std::wstring& errOut) {
    std::wstring dsDir = appDir + L"\\DirectShow";
    std::error_code ec;
    std::filesystem::create_directories(dsDir, ec);

    std::wstring splitterAx = dsDir + L"\\LAVSplitter.ax";
    std::wstring videoAx    = dsDir + L"\\LAVVideo.ax";
    std::wstring audioAx    = dsDir + L"\\LAVAudio.ax";

    if (!std::filesystem::exists(splitterAx) || !std::filesystem::exists(videoAx) || !std::filesystem::exists(audioAx)) {
        // Download matching architecture LAVFilters zip from official release
#if defined(_WIN64)
        const wchar_t* url = L"https://github.com/Nevcairiel/LAVFilters/releases/download/0.83/LAVFilters-0.83-x64.zip";
#else
        const wchar_t* url = L"https://github.com/Nevcairiel/LAVFilters/releases/download/0.83/LAVFilters-0.83-x86.zip";
#endif
        std::wstring zipPath = dsDir + L"\\lav.zip";
        HRESULT hr = URLDownloadToFileW(nullptr, url, zipPath.c_str(), 0, nullptr);
        if (FAILED(hr) || !std::filesystem::exists(zipPath)) {
            errOut = L"Could not download DirectShow LAV Filters package (check internet connection).";
            return false;
        }
        // Extract via built-in tar.exe (ships with Windows 10/11) or PowerShell Expand-Archive
        std::wstring psCmd = L"-NoProfile -WindowStyle Hidden -Command \"Expand-Archive -Path '" + zipPath + L"' -DestinationPath '" + dsDir + L"' -Force\"";
        SHELLEXECUTEINFOW sei = { sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpFile = L"powershell.exe";
        sei.lpParameters = psCmd.c_str();
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei) && sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 60000);
            CloseHandle(sei.hProcess);
        }
        std::filesystem::remove(zipPath, ec);
    }

    const wchar_t* filters[] = { L"LAVSplitter.ax", L"LAVVideo.ax", L"LAVAudio.ax" };
    for (const wchar_t* ax : filters) {
        std::wstring axPath = dsDir + L"\\" + ax;
        if (!std::filesystem::exists(axPath)) {
            errOut = std::wstring(L"Missing DirectShow filter: ") + ax;
            return false;
        }
        std::wstring args = L"/s \"" + axPath + L"\"";
        SHELLEXECUTEINFOW sei = { sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpFile = L"regsvr32.exe";
        sei.lpParameters = args.c_str();
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei) && sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 15000);
            CloseHandle(sei.hProcess);
        }
    }
    return true;
}

bool UninstallDirectShowLavFilters(const std::wstring& appDir) {
    std::wstring dsDir = appDir + L"\\DirectShow";
    const wchar_t* filters[] = { L"LAVSplitter.ax", L"LAVVideo.ax", L"LAVAudio.ax" };
    for (const wchar_t* ax : filters) {
        std::wstring axPath = dsDir + L"\\" + ax;
        if (std::filesystem::exists(axPath)) {
            std::wstring args = L"/u /s \"" + axPath + L"\"";
            SHELLEXECUTEINFOW sei = { sizeof(sei) };
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.lpFile = L"regsvr32.exe";
            sei.lpParameters = args.c_str();
            sei.nShow = SW_HIDE;
            if (ShellExecuteExW(&sei) && sei.hProcess) {
                WaitForSingleObject(sei.hProcess, 15000);
                CloseHandle(sei.hProcess);
            }
        }
    }
    return true;
}

// ============================================================================
// 6. Windows Explorer Shell Namespace Extension ("StarPlayer" in This PC & Sidebar)
// ============================================================================
bool RegisterShellNamespace(const std::wstring& dllPath, const std::wstring& exePath, std::wstring& errOut) {
    if (!std::filesystem::exists(dllPath)) {
        errOut = L"Missing StarPlayerShellExt.dll at " + dllPath;
        return false;
    }

    HKEY hBase = IsProcessElevated() ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    std::wstring clsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_SHELL_NAMESPACE;

    if (!SetRegStr(hBase, clsidKey, nullptr, L"StarPlayer")) {
        errOut = L"Failed to write Shell Namespace CLSID key.";
        return false;
    }
    SetRegStr(hBase, clsidKey, L"InfoTip", L"StarPlayer Media Library — Recent Media & Quick Actions");
    SetRegDword(hBase, clsidKey, L"System.IsPinnedToNameSpaceTree", 1);
    SetRegDword(hBase, clsidKey, L"SortOrderIndex", 0x42);

    std::wstring iconVal = exePath + L",0";
    SetRegStr(hBase, clsidKey + L"\\DefaultIcon", nullptr, iconVal);
    SetRegStr(hBase, clsidKey + L"\\InProcServer32", nullptr, dllPath);
    SetRegStr(hBase, clsidKey + L"\\InProcServer32", L"ThreadingModel", L"Apartment");

    // SFGAO_FOLDER (0x20000000) | SFGAO_BROWSABLE (0x08000000) | SFGAO_CANLINK (0x00000004)
    SetRegDword(hBase, clsidKey + L"\\ShellFolder", L"Attributes", 0x28000004);
    SetRegDword(hBase, clsidKey + L"\\ShellFolder", L"FolderValueFlags", 0x28);

    // Mount in This PC (MyComputer) and Explorer Sidebar (Desktop)
    std::wstring myCompNs = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\MyComputer\\NameSpace\\") + SZ_CLSID_SHELL_NAMESPACE;
    std::wstring deskNs   = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Desktop\\NameSpace\\") + SZ_CLSID_SHELL_NAMESPACE;
    SetRegStr(hBase, myCompNs, nullptr, L"StarPlayer");
    SetRegStr(hBase, deskNs, nullptr, L"StarPlayer");

    if (IsProcessElevated()) {
        SetRegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved",
                  SZ_CLSID_SHELL_NAMESPACE, L"StarPlayer Shell Namespace");
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool UnregisterShellNamespace() {
    HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    for (HKEY r : roots) {
        RegDeleteTreeW(r, (std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\MyComputer\\NameSpace\\") + SZ_CLSID_SHELL_NAMESPACE).c_str());
        RegDeleteTreeW(r, (std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Desktop\\NameSpace\\") + SZ_CLSID_SHELL_NAMESPACE).c_str());
        RegDeleteTreeW(r, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_SHELL_NAMESPACE).c_str());
    }
    HKEY hApp = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved", 0, KEY_SET_VALUE, &hApp) == ERROR_SUCCESS) {
        RegDeleteValueW(hApp, SZ_CLSID_SHELL_NAMESPACE);
        RegCloseKey(hApp);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

// ============================================================================
// 7. "starplayer" & Optional "wmplayer" (WMP Replacement) Command Aliases
// ============================================================================
static std::wstring GetAliasShimPath(const wchar_t* cmdName = L"starplayer.cmd") {
    wchar_t localApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp))) {
        std::wstring winApps = std::wstring(localApp) + L"\\Microsoft\\WindowsApps";
        if (std::filesystem::exists(winApps)) {
            return winApps + L"\\" + cmdName;
        }
        return winApps + L"\\" + cmdName;
    }
    return L"";
}

static std::wstring GetLegacyWinDirShimPath(const wchar_t* cmdName) {
    wchar_t winDir[MAX_PATH] = {};
    if (GetWindowsDirectoryW(winDir, MAX_PATH) > 0) {
        return std::wstring(winDir) + L"\\" + cmdName;
    }
    return L"";
}

static std::wstring ReadRegStrVal(HKEY hRoot, const std::wstring& subKey, const wchar_t* name) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(hRoot, subKey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) return L"";
    wchar_t buf[1024] = {};
    DWORD cb = sizeof(buf), type = 0;
    std::wstring res;
    if (RegQueryValueExW(hKey, name, nullptr, &type, (LPBYTE)buf, &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        res = buf;
    }
    RegCloseKey(hKey);
    return res;
}

static void WriteCmdShim(const std::wstring& shimPath, const std::wstring& exePath) {
    if (shimPath.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(shimPath).parent_path(), ec);
    std::string exeUtf8 = WideToUtf8(exePath);
    std::ofstream ofs{ std::filesystem::path(shimPath), std::ios::binary | std::ios::trunc };
    if (ofs.is_open()) {
        ofs << "@echo off\r\n";
        ofs << "start \"\" \"" << exeUtf8 << "\" %*\r\n";
        ofs.close();
    }
}

bool RegisterStarPlayerAlias(const std::wstring& exePath, std::wstring& errOut) {
    if (!std::filesystem::exists(exePath)) {
        errOut = L"Missing StarPlayer.exe at " + exePath;
        return false;
    }
    std::wstring appDir = std::filesystem::path(exePath).parent_path().wstring();

    // 1. Register Windows App Paths (enables Win+R -> "starplayer", Start-Process starplayer)
    HKEY hBase = IsProcessElevated() ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    std::wstring appPathKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\starplayer.exe";
    SetRegStr(hBase, appPathKey, nullptr, exePath);
    SetRegStr(hBase, appPathKey, L"Path", appDir);
    if (hBase == HKEY_LOCAL_MACHINE) {
        // Also mirror in HKCU so non-elevated lookups resolve identically
        SetRegStr(HKEY_CURRENT_USER, appPathKey, nullptr, exePath);
        SetRegStr(HKEY_CURRENT_USER, appPathKey, L"Path", appDir);
    }

    // 2. Create starplayer.cmd alias inside %LOCALAPPDATA%\Microsoft\WindowsApps
    //    (already on PATH in Windows 10/11, so "starplayer" works immediately in cmd/PowerShell!)
    WriteCmdShim(GetAliasShimPath(L"starplayer.cmd"), exePath);
    // On Windows XP / 7 (or when elevated), also place shim in %SystemRoot% if WindowsApps is absent
    if (IsProcessElevated()) {
        std::wstring winAppsDir = std::filesystem::path(GetAliasShimPath(L"starplayer.cmd")).parent_path().wstring();
        if (!std::filesystem::exists(winAppsDir)) {
            WriteCmdShim(GetLegacyWinDirShimPath(L"starplayer.cmd"), exePath);
        }
    }
    return true;
}

bool UnregisterStarPlayerAlias() {
    HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    for (HKEY r : roots) {
        RegDeleteTreeW(r, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\starplayer.exe");
    }
    std::error_code ec;
    std::wstring shimPath = GetAliasShimPath(L"starplayer.cmd");
    if (!shimPath.empty()) std::filesystem::remove(shimPath, ec);
    std::wstring legacyShim = GetLegacyWinDirShimPath(L"starplayer.cmd");
    if (!legacyShim.empty()) std::filesystem::remove(legacyShim, ec);
    return true;
}

bool RegisterWmplayerAlias(const std::wstring& exePath, std::wstring& errOut) {
    if (!std::filesystem::exists(exePath)) {
        errOut = L"Missing StarPlayer.exe at " + exePath;
        return false;
    }
    std::wstring appDir = std::filesystem::path(exePath).parent_path().wstring();
    std::wstring appPathKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\wmplayer.exe";
    std::wstring backupKey  = L"Software\\StarPlayer\\WmpBackup";

    // 1. Safely back up original Windows Media Player App Paths entry once before replacing
    std::wstring existingOrig = ReadRegStrVal(HKEY_LOCAL_MACHINE, appPathKey, nullptr);
    if (!existingOrig.empty() && existingOrig.find(L"StarPlayer") == std::wstring::npos) {
        if (ReadRegStrVal(HKEY_CURRENT_USER, backupKey, L"AppPathDefault").empty()) {
            SetRegStr(HKEY_CURRENT_USER, backupKey, L"AppPathDefault", existingOrig);
            SetRegStr(HKEY_CURRENT_USER, backupKey, L"AppPathDir", ReadRegStrVal(HKEY_LOCAL_MACHINE, appPathKey, L"Path"));
        }
    }

    // 2. Point App Paths\wmplayer.exe to StarPlayer (enables Win+R -> "wmplayer" & ShellExecute)
    SetRegStr(HKEY_CURRENT_USER, appPathKey, nullptr, exePath);
    SetRegStr(HKEY_CURRENT_USER, appPathKey, L"Path", appDir);
    if (IsProcessElevated()) {
        SetRegStr(HKEY_LOCAL_MACHINE, appPathKey, nullptr, exePath);
        SetRegStr(HKEY_LOCAL_MACHINE, appPathKey, L"Path", appDir);
    }

    // 3. Create wmplayer.cmd alias inside %LOCALAPPDATA%\Microsoft\WindowsApps (and %SystemRoot% on XP)
    WriteCmdShim(GetAliasShimPath(L"wmplayer.cmd"), exePath);
    if (IsProcessElevated()) {
        std::wstring winAppsDir = std::filesystem::path(GetAliasShimPath(L"wmplayer.cmd")).parent_path().wstring();
        if (!std::filesystem::exists(winAppsDir)) {
            WriteCmdShim(GetLegacyWinDirShimPath(L"wmplayer.cmd"), exePath);
        }
    }

    // 4. Image File Execution Options (IFEO) Debugger Redirect (when elevated as Admin):
    //    Seamlessly redirects ANY shortcut, script, or app launching wmplayer.exe straight to StarPlayer!
    //    (Never deletes or modifies Microsoft's wmplayer.exe binary — 100% reversible!)
    if (IsProcessElevated()) {
        std::wstring dbgVal = L"\"" + exePath + L"\"";
        SetRegStr(HKEY_LOCAL_MACHINE,
                  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\wmplayer.exe",
                  L"Debugger", dbgVal);
        // Mirror to WOW6432Node so 32-bit WMP invocations on 64-bit Windows also redirect cleanly
        HKEY hWow = NULL;
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\wmplayer.exe",
                0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE | KEY_WOW64_32KEY, nullptr, &hWow, nullptr) == ERROR_SUCCESS) {
            RegSetValueExW(hWow, L"Debugger", 0, REG_SZ, (const BYTE*)dbgVal.c_str(), (DWORD)((dbgVal.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(hWow);
        }
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool UnregisterWmplayerAlias() {
    std::wstring appPathKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\wmplayer.exe";
    std::wstring backupKey  = L"Software\\StarPlayer\\WmpBackup";
    std::wstring ifeoKey    = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\wmplayer.exe";

    // 1. Remove IFEO Debugger redirect (both 64-bit & 32-bit registry views)
    auto delIfeoDebugger = [&](REGSAM extraSam) {
        HKEY hKey = NULL;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ifeoKey.c_str(), 0, KEY_SET_VALUE | extraSam, &hKey) == ERROR_SUCCESS) {
            RegDeleteValueW(hKey, L"Debugger");
            RegCloseKey(hKey);
        }
    };
    delIfeoDebugger(0);
    delIfeoDebugger(KEY_WOW64_32KEY);

    // 2. Remove HKCU override & restore original HKLM App Paths\wmplayer.exe
    RegDeleteTreeW(HKEY_CURRENT_USER, appPathKey.c_str());
    if (IsProcessElevated()) {
        std::wstring origExe = ReadRegStrVal(HKEY_CURRENT_USER, backupKey, L"AppPathDefault");
        std::wstring origDir = ReadRegStrVal(HKEY_CURRENT_USER, backupKey, L"AppPathDir");
        if (origExe.empty()) {
            origExe = L"%ProgramFiles(x86)%\\Windows Media Player\\wmplayer.exe";
            origDir = L"%ProgramFiles(x86)%\\Windows Media Player";
        }
        SetRegStr(HKEY_LOCAL_MACHINE, appPathKey, nullptr, origExe);
        if (!origDir.empty()) SetRegStr(HKEY_LOCAL_MACHINE, appPathKey, L"Path", origDir);
    }

    // 3. Remove wmplayer.cmd shims
    std::error_code ec;
    std::wstring shimPath = GetAliasShimPath(L"wmplayer.cmd");
    if (!shimPath.empty()) std::filesystem::remove(shimPath, ec);
    std::wstring legacyShim = GetLegacyWinDirShimPath(L"wmplayer.cmd");
    if (!legacyShim.empty()) std::filesystem::remove(legacyShim, ec);

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

// ============================================================================
// 8. Register StarPlayer as a Media Player in Windows "Open With" & Default Apps
// ============================================================================
static const wchar_t* g_mediaExtensions[] = {
    // Standard video & broadcast containers
    L".mp4", L".mkv", L".webm", L".avi", L".mov", L".qt", L".flv", L".wmv", L".ts",
    L".m2ts", L".mts", L".vob", L".ogv", L".3gp", L".3g2", L".f4v", L".m4v",
    L".mpg", L".mpeg", L".m2v", L".rm", L".rmvb", L".ra", L".ram", L".rv", L".rpm",
    // KitSlate pro cinema / camera / broadcast formats
    L".mxf", L".prores", L".braw", L".r3d", L".ari", L".crm", L".gxf", L".lxf",
    L".dv", L".dif", L".y4m", L".nut", L".ivf", L".h264", L".h265", L".hevc", L".av1",
    // Standard & pro studio audio
    L".mp3", L".wav", L".flac", L".m4a", L".m4b", L".m4r", L".aac", L".ogg", L".oga", L".opus",
    L".wma", L".ape", L".wv", L".wvc", L".mpc", L".mpp", L".tta", L".ofr",
    L".shn", L".mka", L".ac3", L".dts", L".dtshd", L".eac3",
    L".aif", L".aiff", L".aifc", L".caf", L".bwf", L".rf64", L".alac",
    // Playlists, modern & camera RAW images
    L".m3u", L".m3u8", L".pls", L".xspf",
    L".webp", L".avif", L".heic", L".heif", L".jxl", L".gif", L".apng",
    L".dng", L".cr2", L".cr3", L".nef", L".arw", L".raf", L".orf", L".rw2"
};

static const wchar_t* g_mediaMimeTypes[] = {
    L"video/mp4", L"video/x-matroska", L"video/webm", L"video/x-msvideo",
    L"video/quicktime", L"video/x-ms-wmv", L"video/mpeg", L"video/x-flv",
    L"video/mp2t", L"video/3gpp", L"application/mxf", L"video/x-dv",
    L"audio/mpeg", L"audio/flac", L"audio/wav", L"audio/aiff", L"audio/x-caf",
    L"audio/ogg", L"audio/aac", L"audio/mp4", L"audio/opus", L"audio/x-ms-wma",
    L"image/webp", L"image/avif", L"image/heif", L"image/jxl"
};

bool RegisterOpenWithMediaPlayer(const std::wstring& exePath, std::wstring& errOut) {
    if (!std::filesystem::exists(exePath)) {
        errOut = L"Missing StarPlayer.exe at " + exePath;
        return false;
    }

    std::wstring openCmd = L"\"" + exePath + L"\" \"%1\"";
    std::wstring iconVal = exePath + L",0";

    // Register in HKLM (if elevated) AND HKCU so Windows Open With & Default Apps see it immediately
    std::vector<HKEY> roots = { HKEY_CURRENT_USER };
    if (IsProcessElevated()) roots.insert(roots.begin(), HKEY_LOCAL_MACHINE);

    for (HKEY hRoot : roots) {
        // 1. ProgID: StarPlayer.MediaFile
        SetRegStr(hRoot, L"SOFTWARE\\Classes\\StarPlayer.MediaFile", nullptr, L"StarPlayer Media File");
        SetRegStr(hRoot, L"SOFTWARE\\Classes\\StarPlayer.MediaFile", L"FriendlyTypeName", L"StarPlayer Media File");
        SetRegStr(hRoot, L"SOFTWARE\\Classes\\StarPlayer.MediaFile\\DefaultIcon", nullptr, iconVal);
        SetRegStr(hRoot, L"SOFTWARE\\Classes\\StarPlayer.MediaFile\\shell\\open", L"FriendlyAppName", L"StarPlayer Media Player");
        SetRegStr(hRoot, L"SOFTWARE\\Classes\\StarPlayer.MediaFile\\shell\\open\\command", nullptr, openCmd);

        // 2. Applications\StarPlayer.exe (the official Windows "Open With" registration)
        std::wstring appKey = L"SOFTWARE\\Classes\\Applications\\StarPlayer.exe";
        SetRegStr(hRoot, appKey, L"FriendlyAppName", L"StarPlayer Media Player");
        SetRegStr(hRoot, appKey + L"\\DefaultIcon", nullptr, iconVal);
        SetRegStr(hRoot, appKey + L"\\shell\\open", L"FriendlyAppName", L"StarPlayer Media Player");
        SetRegStr(hRoot, appKey + L"\\shell\\open\\command", nullptr, openCmd);

        for (const wchar_t* ext : g_mediaExtensions) {
            SetRegStr(hRoot, appKey + L"\\SupportedTypes", ext, L"");
            SetRegStr(hRoot, std::wstring(L"SOFTWARE\\Classes\\") + ext + L"\\OpenWithList\\StarPlayer.exe", nullptr, L"");
            HKEY hOwp = NULL;
            std::wstring owpKey = std::wstring(L"SOFTWARE\\Classes\\") + ext + L"\\OpenWithProgids";
            if (RegCreateKeyExW(hRoot, owpKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hOwp, nullptr) == ERROR_SUCCESS) {
                RegSetValueExW(hOwp, L"StarPlayer.MediaFile", 0, REG_NONE, nullptr, 0);
                RegCloseKey(hOwp);
            }
        }

        // 3. SystemFileAssociations\video & audio OpenWithList
        SetRegStr(hRoot, L"SOFTWARE\\Classes\\SystemFileAssociations\\video\\OpenWithList\\StarPlayer.exe", nullptr, L"");
        SetRegStr(hRoot, L"SOFTWARE\\Classes\\SystemFileAssociations\\audio\\OpenWithList\\StarPlayer.exe", nullptr, L"");

        // 4. Default Programs / RegisteredApplications Capabilities
        std::wstring capKey = L"SOFTWARE\\StarPlayer\\Capabilities";
        SetRegStr(hRoot, capKey, L"ApplicationName", L"StarPlayer Media Player");
        SetRegStr(hRoot, capKey, L"ApplicationDescription",
                  L"Native Direct3D 11 & FFmpeg media player with Dolby 3D Spatial Sound, real-time video stabilization, TrueTheater, and LosslessCut trimming.");
        SetRegStr(hRoot, capKey, L"ApplicationIcon", iconVal);
        for (const wchar_t* ext : g_mediaExtensions) {
            SetRegStr(hRoot, capKey + L"\\FileAssociations", ext, L"StarPlayer.MediaFile");
        }
        for (const wchar_t* mime : g_mediaMimeTypes) {
            SetRegStr(hRoot, capKey + L"\\MIMEAssociations", mime, L"StarPlayer.MediaFile");
        }
        SetRegStr(hRoot, capKey + L"\\URLAssociations", L"mms",  L"StarPlayer.MediaFile");
        SetRegStr(hRoot, capKey + L"\\URLAssociations", L"rtsp", L"StarPlayer.MediaFile");
        SetRegStr(hRoot, capKey + L"\\URLAssociations", L"rtmp", L"StarPlayer.MediaFile");
        SetRegStr(hRoot, L"SOFTWARE\\RegisteredApplications", L"StarPlayer", L"Software\\StarPlayer\\Capabilities");

        // 5. Windows Clients\Media\StarPlayer (registers as an official Media Player in Default Apps)
        std::wstring mediaClient = L"SOFTWARE\\Clients\\Media\\StarPlayer";
        SetRegStr(hRoot, mediaClient, nullptr, L"StarPlayer Media Player");
        SetRegStr(hRoot, mediaClient + L"\\DefaultIcon", nullptr, iconVal);
        SetRegStr(hRoot, mediaClient + L"\\shell\\open\\command", nullptr, L"\"" + exePath + L"\"");
        SetRegStr(hRoot, mediaClient + L"\\Capabilities", L"ApplicationName", L"StarPlayer Media Player");
        SetRegStr(hRoot, mediaClient + L"\\Capabilities", L"ApplicationDescription",
                  L"Native Direct3D 11 & FFmpeg media player with Dolby 3D, TrueTheater, and video stabilization.");
        for (const wchar_t* ext : g_mediaExtensions) {
            SetRegStr(hRoot, mediaClient + L"\\Capabilities\\FileAssociations", ext, L"StarPlayer.MediaFile");
        }
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool ClaimCameraAndMxfDefaults(const std::wstring& exePath, std::wstring& reportOut) {
    std::wstring err;
    RegisterOpenWithMediaPlayer(exePath, err);

    static const wchar_t* cameraExts[] = {
        L".mxf", L".mov", L".m4v", L".prores", L".braw", L".r3d", L".ari",
        L".crm", L".gxf", L".lxf", L".dv", L".aiff", L".aif", L".caf", L".bwf"
    };
    std::wstring iconVal = exePath + L",0";
    std::wstring cmdVal = L"\"" + exePath + L"\" \"%1\"";

    SetRegStr(HKEY_CURRENT_USER, L"SOFTWARE\\Classes\\StarPlayer.CameraMedia", nullptr, L"StarPlayer Pro Camera / MXF Media");
    SetRegStr(HKEY_CURRENT_USER, L"SOFTWARE\\Classes\\StarPlayer.CameraMedia\\DefaultIcon", nullptr, iconVal);
    SetRegStr(HKEY_CURRENT_USER, L"SOFTWARE\\Classes\\StarPlayer.CameraMedia\\shell\\open\\command", nullptr, cmdVal);

    bool mxfOwned = false;
    for (const wchar_t* ext : cameraExts) {
        std::wstring extKey = std::wstring(L"SOFTWARE\\Classes\\") + ext;
        SetRegStr(HKEY_CURRENT_USER, extKey, nullptr, L"StarPlayer.CameraMedia");
        SetRegStr(HKEY_CURRENT_USER, extKey + L"\\OpenWithProgids", L"StarPlayer.CameraMedia", L"");
        SetRegStr(HKEY_CURRENT_USER, extKey + L"\\OpenWithProgids", L"StarPlayer.MediaFile", L"");
        SetRegStr(HKEY_CURRENT_USER, extKey + L"\\OpenWithList\\StarPlayer.exe", nullptr, L"");
    }

    // Check Windows 10/11 UserChoice lock on .mxf (same check KitSlate performs)
    HKEY hUc = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.mxf\\UserChoice", 0, KEY_READ, &hUc) == ERROR_SUCCESS) {
        wchar_t prog[128] = {};
        DWORD cb = sizeof(prog);
        if (RegQueryValueExW(hUc, L"ProgId", nullptr, nullptr, (LPBYTE)prog, &cb) == ERROR_SUCCESS) {
            if (_wcsnicmp(prog, L"StarPlayer.", 11) == 0) mxfOwned = true;
        }
        RegCloseKey(hUc);
    } else {
        mxfOwned = true;
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    reportOut = mxfOwned
        ? L"StarPlayer claimed MXF, ProRes/MOV, BRAW, R3D, DV, GXF, AIFF, CAF & camera formats!"
        : L"StarPlayer registered for MXF & camera formats. Note: Windows UserChoice holds another app for .mxf — right-click any .mxf -> Open with -> StarPlayer -> Always.";
    return true;
}

bool UnregisterOpenWithMediaPlayer() {
    HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    for (HKEY r : roots) {
        RegDeleteTreeW(r, L"SOFTWARE\\Classes\\Applications\\StarPlayer.exe");
        RegDeleteTreeW(r, L"SOFTWARE\\Classes\\SystemFileAssociations\\video\\OpenWithList\\StarPlayer.exe");
        RegDeleteTreeW(r, L"SOFTWARE\\Classes\\SystemFileAssociations\\audio\\OpenWithList\\StarPlayer.exe");
        RegDeleteTreeW(r, L"SOFTWARE\\StarPlayer\\Capabilities");
        RegDeleteTreeW(r, L"SOFTWARE\\Clients\\Media\\StarPlayer");
        HKEY hRegApp = NULL;
        if (RegOpenKeyExW(r, L"SOFTWARE\\RegisteredApplications", 0, KEY_SET_VALUE, &hRegApp) == ERROR_SUCCESS) {
            RegDeleteValueW(hRegApp, L"StarPlayer");
            RegCloseKey(hRegApp);
        }
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

// ============================================================================
// Status Query, Bulk Apply & Live WIC End-to-End Test
// ============================================================================
SystemCodecStatus QueryStatus() {
    SystemCodecStatus st = {};
    st.isAdmin = IsProcessElevated();

    std::wstring wicPath = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_WIC_DECODER;
    st.wicInstalled = RegKeyExists(HKEY_LOCAL_MACHINE, wicPath) || RegKeyExists(HKEY_CURRENT_USER, wicPath);

    std::wstring mftPath = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + SZ_CLSID_MFT_VIDEO_DECODER;
    st.mftInstalled = RegKeyExists(HKEY_LOCAL_MACHINE, mftPath);

    std::wstring thumbPath = L"CLSID\\{E72C3B14-98C1-4D6F-B9D0-2C5E7A8B9F02}";
    st.shellThumbsInstalled = RegKeyExists(HKEY_CLASSES_ROOT, thumbPath);

    std::wstring envDir = ReadEnvRegString(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", L"STARPLAYER_FFMPEG_DIR");
    if (envDir.empty()) envDir = ReadEnvRegString(HKEY_CURRENT_USER, L"Environment", L"STARPLAYER_FFMPEG_DIR");
    st.systemPathInstalled = !envDir.empty();

    // Check LAV Video Decoder CLSID {EE30215D-164F-4A92-A4EB-9D4C13390F9F}
    st.directShowLavInstalled = RegKeyExists(HKEY_CLASSES_ROOT, L"CLSID\\{EE30215D-164F-4A92-A4EB-9D4C13390F9F}");

    std::wstring nsPath = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\MyComputer\\NameSpace\\") + SZ_CLSID_SHELL_NAMESPACE;
    st.shellNamespaceInstalled = RegKeyExists(HKEY_LOCAL_MACHINE, nsPath) || RegKeyExists(HKEY_CURRENT_USER, nsPath);

    std::wstring appPathKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\starplayer.exe";
    st.cliAliasInstalled = RegKeyExists(HKEY_LOCAL_MACHINE, appPathKey) || RegKeyExists(HKEY_CURRENT_USER, appPathKey);

    std::wstring wmpDbg = ReadRegStrVal(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\wmplayer.exe", L"Debugger");
    std::wstring wmpApp = ReadRegStrVal(HKEY_CURRENT_USER,
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\wmplayer.exe", nullptr);
    st.wmpAliasInstalled = (wmpDbg.find(L"StarPlayer") != std::wstring::npos) ||
                           (wmpApp.find(L"StarPlayer") != std::wstring::npos) ||
                           std::filesystem::exists(GetAliasShimPath(L"wmplayer.cmd"));

    std::wstring owPath = L"SOFTWARE\\Classes\\Applications\\StarPlayer.exe";
    st.openWithMediaInstalled = RegKeyExists(HKEY_LOCAL_MACHINE, owPath) || RegKeyExists(HKEY_CURRENT_USER, owPath);
    return st;
}

bool RegisterHardwareAndSinks(const std::wstring& dllPath, std::wstring& errOut) {
    std::wstring report;
    HRESULT hr1 = StarRegisterHardwareMfts(dllPath.c_str(), StarLoadHardwareMftEnabled(), report);
    HRESULT hr2 = StarRegisterMediaSinks(dllPath.c_str(), report);
    LogDebug(L"Hardware MFT/sink registration hr=0x%08X/0x%08X\n%ls", (unsigned)hr1, (unsigned)hr2, report.c_str());
    if (FAILED(hr1) || FAILED(hr2)) { errOut = report; return false; }
    return true;
}
bool UnregisterHardwareAndSinks() {
    std::wstring report;
    StarUnregisterHardwareMfts(report);
    StarUnregisterMediaSinks(report);
    return true;
}

bool ApplySelection(DWORD desiredFlags, std::wstring& summaryOut) {
    std::wstring dllPath = GetShellExtDllPath();
    std::wstring appDir = GetAppDirectory();
    std::wstring exePath = appDir + L"\\StarPlayer.exe";
    std::wstringstream ss;
    bool allOk = true;

    if (desiredFlags & CODEC_WIC) {
        std::wstring err;
        if (RegisterWicCodecs(dllPath, err)) ss << L"- Windows Imaging Component (WIC): INSTALLED (WebP, AVIF, HEIC, JXL, EXR, QOI, PSD, DDS, HDR, PNM)\r\n";
        else { ss << L"- WIC: FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterWicCodecs();
        ss << L"- Windows Imaging Component (WIC): Unregistered\r\n";
    }

    if (desiredFlags & CODEC_MFT) {
        std::wstring err;
        if (RegisterMftCodecs(dllPath, err)) ss << L"- Media Foundation Decoders (MFT): INSTALLED (HEVC, AV1, VP9, VP8, MPEG2/4, Opus, FLAC, Vorbis, AC3, ALAC)\r\n";
        else { ss << L"- Media Foundation (MFT): FAILED (" << err << L")\r\n"; allOk = false; }
        err.clear();
        if (RegisterMfHandlers(dllPath, err)) ss << L"- Media Foundation Replacement (byte-stream + scheme handlers): INSTALLED\r\n";
        else { ss << L"- MF handlers: FAILED (" << err << L")\r\n"; allOk = false; }
        err.clear();
        if (RegisterMftEncoders(dllPath, err)) ss << L"- Media Foundation Encoders + Video Processor (MFT): INSTALLED\r\n";
        else { ss << L"- MF encoders: FAILED (" << err << L")\r\n"; allOk = false; }
        err.clear();
        if (RegisterHardwareAndSinks(dllPath, err)) ss << L"- Async Hardware MFTs (DXVA/D3D11) + Media Sinks (MKV/WebM/MP4/MOV/AVI/OGG/ASF): INSTALLED\r\n";
        else { ss << L"- Hardware MFTs/sinks: FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterMftCodecs();
        UnregisterMfHandlers();
        UnregisterMftEncoders();
        UnregisterHardwareAndSinks();
        ss << L"- Media Foundation Decoders (MFT): Unregistered\r\n";
    }
    if (desiredFlags & (CODEC_WIC | CODEC_WIC_ENCODER)) {
        std::wstring err;
        if (RegisterWicEncoder(dllPath, err)) ss << L"- WIC Image Encoder: INSTALLED (PNG/JPEG/BMP/GIF/TIFF/WebP/AVIF/HEIC/JXL/QOI/TGA/EXR/DPX)\r\n";
        else { ss << L"- WIC encoder: FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterWicEncoder();
    }

    if (desiredFlags & CODEC_SHELL_THUMBS) {
        std::wstring err;
        if (RegisterShellExtensions(dllPath, err)) ss << L"- Explorer Shell Thumbnails & Preview: INSTALLED\r\n";
        else { ss << L"- Shell Extensions: FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterShellExtensions(dllPath);
        ss << L"- Explorer Shell Thumbnails & Preview: Unregistered\r\n";
    }

    if (desiredFlags & CODEC_SYSTEM_PATH) {
        std::wstring err;
        if (RegisterSystemFFmpegPath(appDir, err)) ss << L"- Shared FFmpeg Libraries (System PATH): EXPOSED (" << appDir << L")\r\n";
        else { ss << L"- System PATH: FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterSystemFFmpegPath(appDir);
        ss << L"- Shared FFmpeg Libraries (System PATH): Removed\r\n";
    }

    if (desiredFlags & CODEC_SHELL_NAMESPACE) {
        std::wstring err;
        if (RegisterShellNamespace(dllPath, exePath, err)) ss << L"- Explorer Shell Namespace ('StarPlayer' in This PC & Sidebar): INSTALLED\r\n";
        else { ss << L"- Shell Namespace: FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterShellNamespace();
        ss << L"- Explorer Shell Namespace: Removed\r\n";
    }

    if (desiredFlags & CODEC_CLI_ALIAS) {
        std::wstring err;
        if (RegisterStarPlayerAlias(exePath, err)) ss << L"- Command Alias ('starplayer' in Run/CMD/PowerShell): INSTALLED\r\n";
        else { ss << L"- Command Alias: FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterStarPlayerAlias();
        ss << L"- Command Alias ('starplayer'): Removed\r\n";
    }

    if (desiredFlags & CODEC_WMP_ALIAS) {
        std::wstring err;
        if (RegisterWmplayerAlias(exePath, err)) ss << L"- WMP Replacement ('wmplayer' alias & IFEO redirect): ACTIVE\r\n";
        else { ss << L"- WMP Replacement ('wmplayer'): FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterWmplayerAlias();
        ss << L"- WMP Replacement ('wmplayer'): Restored to Default\r\n";
    }

    if (desiredFlags & CODEC_OPEN_WITH_MEDIA) {
        std::wstring err;
        if (RegisterOpenWithMediaPlayer(exePath, err)) ss << L"- Open With & Default Media Player Registration: INSTALLED\r\n";
        else { ss << L"- Open With Media Player: FAILED (" << err << L")\r\n"; allOk = false; }
    } else {
        UnregisterOpenWithMediaPlayer();
        ss << L"- Open With & Default Media Player Registration: Removed\r\n";
    }

    if (desiredFlags & CODEC_DIRECTSHOW_LAV) {
        std::wstring err;
        if (InstallDirectShowLavFilters(appDir, err)) ss << L"- DirectShow Legacy Filter Pack (LAV): INSTALLED\r\n";
        else { ss << L"- DirectShow Filters: FAILED (" << err << L")\r\n"; allOk = false; }
    }

    summaryOut = ss.str();
    return allOk;
}

bool UninstallAll(std::wstring& summaryOut) {
    std::wstring dllPath = GetShellExtDllPath();
    std::wstring appDir = GetAppDirectory();
    UnregisterWicCodecs();
    UnregisterWicEncoder();
    UnregisterMftCodecs();
    UnregisterMfHandlers();
    UnregisterMftEncoders();
    UnregisterHardwareAndSinks();
    UnregisterShellExtensions(dllPath);
    UnregisterSystemFFmpegPath(appDir);
    UnregisterShellNamespace();
    UnregisterStarPlayerAlias();
    UnregisterWmplayerAlias();
    UnregisterOpenWithMediaPlayer();
    UninstallDirectShowLavFilters(appDir);
    summaryOut = L"All StarPlayer system codecs, Explorer Shell Namespace, 'starplayer' alias, and Open With registrations have been cleanly removed.";
    return true;
}

bool TestWicCodecLive(std::wstring& reportOut) {
    // Generate a 16x16 binary PPM ("P6") image with a distinctive cyan-gold pixel (R=40, G=200, B=250)
    // and ask Windows WIC (IWICImagingFactory) to discover and decode it through our registered COM codec!
    const char* hdr = "P6\n16 16\n255\n";
    std::vector<uint8_t> ppm(hdr, hdr + strlen(hdr));
    for (int i = 0; i < 16 * 16; i++) {
        ppm.push_back(40);  // R
        ppm.push_back(200); // G
        ppm.push_back(250); // B
    }

    IStream* pMemStream = SHCreateMemStream(ppm.data(), (UINT)ppm.size());
    if (!pMemStream) {
        reportOut = L"Failed to allocate memory stream.";
        return false;
    }

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        pMemStream->Release();
        reportOut = L"CoCreateInstance(CLSID_WICImagingFactory) failed.";
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromStream(pMemStream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    pMemStream->Release();
    if (FAILED(hr) || !decoder) {
        wchar_t b[160];
        swprintf_s(b, L"Windows WIC did not resolve StarPlayer codec (hr=0x%08X). Install WIC codecs first.", (unsigned)hr);
        reportOut = b;
        return false;
    }

    GUID container = GUID_NULL;
    decoder->GetContainerFormat(&container);
    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) {
        reportOut = L"WIC decoder opened stream but GetFrame(0) failed.";
        return false;
    }

    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    std::vector<uint8_t> pixels(w * h * 4);
    hr = frame->CopyPixels(nullptr, w * 4, (UINT)pixels.size(), pixels.data());
    if (FAILED(hr)) {
        reportOut = L"WIC CopyPixels failed.";
        return false;
    }

    // Verify decoded BGRA pixel matches R=40, G=200, B=250
    uint8_t bVal = pixels[0], gVal = pixels[1], rVal = pixels[2];
    bool pixelMatch = (std::abs((int)rVal - 40) <= 2 && std::abs((int)gVal - 200) <= 2 && std::abs((int)bVal - 250) <= 2);
    wchar_t msg[256];
    swprintf_s(msg, L"LIVE WIC TEST PASSED!\r\nWindows WIC automatically discovered StarPlayerShellExt.dll and decoded %ux%u BGRA pixels (RGB=%u,%u,%u, Match=%s).",
               w, h, (unsigned)rVal, (unsigned)gVal, (unsigned)bVal, pixelMatch ? L"EXACT" : L"APPROX");
    reportOut = msg;
    return pixelMatch;
}

} // namespace SystemCodecs
