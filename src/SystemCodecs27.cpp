// StarPlayer v2.7.0 — Media Foundation replacement layer registration,
// WIC encoder registration, replace modes (Stock / Star Preferred / Star Only)
// with stock-handler backup + restore, and --test-mf diagnostics.
//
// Honest limits: System32 mfplat.dll / mf.dll / windowscodecs.dll are never
// overwritten or deleted. PlayReady/Widevine/HDCP protected playback is not
// replaced. Stock decoder MFTs are not unregistered in Star Only mode: there
// is no documented, safely reversible way to disable them system-wide, so
// they are enumerated and reported instead. Stock MF byte-stream and scheme
// handlers for extensions/schemes Star claims ARE backed up (plain-text
// backup file) and disabled, and RestoreStockCodecs() puts them back.
#include "SystemCodecs.h"
#include "MftEncoder.h"
#include "MftPerCodec.h"
#include "MftHardware.h"
#include "MfSink.h"
#include "Version.h"
#include <wincodec.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace SystemCodecs {

static bool SetStr(HKEY root, const std::wstring& key, const wchar_t* name, const std::wstring& val) {
    HKEY h = nullptr;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(h, name, 0, REG_SZ, (const BYTE*)val.c_str(), (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}
static bool SetDword(HKEY root, const std::wstring& key, const wchar_t* name, DWORD val) {
    HKEY h = nullptr;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(h, name, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}
static std::wstring GetStr(HKEY root, const std::wstring& key, const wchar_t* name) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return L"";
    wchar_t buf[1024] = {};
    DWORD sz = sizeof(buf), type = 0;
    LONG r = RegQueryValueExW(h, name, nullptr, &type, (LPBYTE)buf, &sz);
    RegCloseKey(h);
    return (r == ERROR_SUCCESS && type == REG_SZ) ? std::wstring(buf) : L"";
}
static void RegisterComClass(const wchar_t* clsid, const wchar_t* name, const std::wstring& dllPath) {
    for (const wchar_t* prefix : { L"SOFTWARE\\Classes\\CLSID\\", L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\" }) {
        std::wstring key = std::wstring(prefix) + clsid;
        SetStr(HKEY_LOCAL_MACHINE, key, nullptr, name);
        SetStr(HKEY_LOCAL_MACHINE, key + L"\\InProcServer32", nullptr, dllPath);
        SetStr(HKEY_LOCAL_MACHINE, key + L"\\InProcServer32", L"ThreadingModel", L"Both");
    }
}
static void UnregisterComClass(const wchar_t* clsid) {
    for (const wchar_t* prefix : { L"SOFTWARE\\Classes\\CLSID\\", L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\" })
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(prefix) + clsid).c_str());
}

// Containers stock MF cannot open (or opens poorly) + audio containers.
struct HandlerSpec { const wchar_t* ext; const wchar_t* mime; };
static const HandlerSpec g_byteStreamHandlers[] = {
    {L".mkv", L"video/x-matroska"}, {L".mka", L"audio/x-matroska"}, {L".webm", L"video/webm"},
    {L".avi", L"video/x-msvideo"}, {L".mov", L"video/quicktime"}, {L".qt", L"video/quicktime"},
    {L".flv", L"video/x-flv"}, {L".f4v", L"video/x-f4v"}, {L".ts", L"video/mp2t"},
    {L".m2ts", L"video/mp2t"}, {L".mts", L"video/mp2t"}, {L".ogv", L"video/ogg"},
    {L".ogg", L"audio/ogg"}, {L".oga", L"audio/ogg"}, {L".opus", L"audio/opus"},
    {L".rm", L"application/vnd.rn-realmedia"}, {L".rmvb", L"application/vnd.rn-realmedia-vbr"},
    {L".vob", L"video/dvd"}, {L".mxf", L"application/mxf"}, {L".gxf", L"application/gxf"},
    {L".asf", L"video/x-ms-asf"}, {L".wmv", L"video/x-ms-wmv"}, {L".wma", L"audio/x-ms-wma"},
    {L".mp4", L"video/mp4"}, {L".m4v", L"video/x-m4v"}, {L".m4a", L"audio/x-m4a"},
    {L".3gp", L"video/3gpp"}, {L".3g2", L"video/3gpp2"}, {L".mpg", L"video/mpeg"},
    {L".mpeg", L"video/mpeg"}, {L".m2v", L"video/mpeg"}, {L".divx", L"video/divx"},
    {L".flac", L"audio/flac"}, {L".ape", L"audio/x-ape"}, {L".wv", L"audio/x-wavpack"},
    {L".wvc", L"audio/x-wavpack"}, {L".tta", L"audio/x-tta"}, {L".mpc", L"audio/x-musepack"},
    {L".shn", L"audio/x-shorten"}, {L".ofr", L"audio/x-optimfrog"}, {L".ac3", L"audio/ac3"},
    {L".eac3", L"audio/eac3"}, {L".dts", L"audio/vnd.dts"}, {L".dtshd", L"audio/vnd.dts.hd"},
    {L".aif", L"audio/aiff"}, {L".aiff", L"audio/aiff"}, {L".caf", L"audio/x-caf"},
    {L".dsf", L"audio/x-dsf"}, {L".dff", L"audio/x-dff"}, {L".wav", L"audio/wav"},
    {L".mp3", L"audio/mpeg"}, {L".aac", L"audio/aac"}, {L".m3u8", L"application/vnd.apple.mpegurl"},
    {L".mpd", L"application/dash+xml"}, {L".nut", L"video/x-nut"}, {L".ivf", L"video/x-ivf"},
    {L".y4m", L"video/x-y4m"}, {L".bik", L"video/x-bink"}, {L".smk", L"video/x-smacker"},
    {L".wtv", L"video/x-ms-wtv"}, {L".dvr-ms", L"video/x-ms-dvr"}, {L".dv", L"video/dv"},
    {L".lxf", L"application/lxf"}, {L".m4b", L"audio/x-m4b"}, {L".amr", L"audio/amr"},
    {L".awb", L"audio/amr-wb"}, {L".spx", L"audio/ogg"}, {L".w64", L"audio/x-w64"},
    {L".rf64", L"audio/x-rf64"}, {L".bwf", L"audio/x-bwf"},
};
static const wchar_t* g_schemes[] = { L"http", L"https", L"hls", L"dash", L"rtsp", L"rtmp", L"rtmps", L"mms", L"starplayer" };

static const wchar_t* MF_BASE = L"SOFTWARE\\Microsoft\\Windows Media Foundation\\";
static const wchar_t* MF_BASE32 = L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows Media Foundation\\";

bool RegisterMfHandlers(const std::wstring& dllPath, std::wstring& errOut) {
    if (!std::filesystem::exists(dllPath)) { errOut = L"Missing StarPlayerShellExt.dll at " + dllPath; return false; }
    if (!IsProcessElevated()) { errOut = L"Administrator privileges are required to register Media Foundation handlers."; return false; }
    RegisterComClass(SZ_CLSID_BYTE_STREAM_HANDLER, L"StarPlayer FFmpeg Byte Stream Handler", dllPath);
    RegisterComClass(SZ_CLSID_SCHEME_HANDLER, L"StarPlayer FFmpeg Scheme Handler", dllPath);
    for (const wchar_t* base : { MF_BASE, MF_BASE32 }) {
        for (const auto& hs : g_byteStreamHandlers) {
            SetStr(HKEY_LOCAL_MACHINE, std::wstring(base) + L"ByteStreamHandlers\\" + hs.ext + L"\\" + SZ_CLSID_BYTE_STREAM_HANDLER,
                   nullptr, L"StarPlayer FFmpeg Byte Stream Handler");
            SetStr(HKEY_LOCAL_MACHINE, std::wstring(base) + L"ByteStreamHandlers\\" + hs.mime + L"\\" + SZ_CLSID_BYTE_STREAM_HANDLER,
                   nullptr, L"StarPlayer FFmpeg Byte Stream Handler");
        }
        for (const wchar_t* scheme : g_schemes) {
            SetStr(HKEY_LOCAL_MACHINE, std::wstring(base) + L"SchemeHandlers\\" + scheme + L"\\" + SZ_CLSID_SCHEME_HANDLER,
                   nullptr, L"StarPlayer FFmpeg Scheme Handler");
        }
    }
    return true;
}

bool UnregisterMfHandlers() {
    for (const wchar_t* base : { MF_BASE, MF_BASE32 }) {
        for (const auto& hs : g_byteStreamHandlers) {
            RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(base) + L"ByteStreamHandlers\\" + hs.ext + L"\\" + SZ_CLSID_BYTE_STREAM_HANDLER).c_str());
            RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(base) + L"ByteStreamHandlers\\" + hs.mime + L"\\" + SZ_CLSID_BYTE_STREAM_HANDLER).c_str());
        }
        for (const wchar_t* scheme : g_schemes)
            RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(base) + L"SchemeHandlers\\" + scheme + L"\\" + SZ_CLSID_SCHEME_HANDLER).c_str());
    }
    UnregisterComClass(SZ_CLSID_BYTE_STREAM_HANDLER);
    UnregisterComClass(SZ_CLSID_SCHEME_HANDLER);
    return true;
}

bool RegisterMftEncoders(const std::wstring& dllPath, std::wstring& errOut) {
    if (!std::filesystem::exists(dllPath)) { errOut = L"Missing StarPlayerShellExt.dll at " + dllPath; return false; }
    if (!IsProcessElevated()) { errOut = L"Administrator privileges are required to register Media Foundation encoders."; return false; }
    RegisterComClass(SZ_CLSID_MFT_VIDEO_ENCODER, L"StarPlayer FFmpeg Video Encoder MFT", dllPath);
    RegisterComClass(SZ_CLSID_MFT_AUDIO_ENCODER, L"StarPlayer FFmpeg Audio Encoder MFT", dllPath);
    RegisterComClass(SZ_CLSID_MFT_VIDEO_PROCESSOR, L"StarPlayer FFmpeg Video Processor MFT", dllPath);
#ifndef STARPLAYER_XP
    std::vector<MFT_REGISTER_TYPE_INFO> in, out;
    CStarMftVideoEncoder::GetRegistrationTypes(in, out);
    wchar_t vn[] = L"StarPlayer Universal FFmpeg Video Encoder (H264/HEVC/AV1/VP9)";
    HRESULT hrV = in.empty() || out.empty() ? S_OK :
        MFTRegister(CLSID_StarPlayerMftVideoEncoder, MFT_CATEGORY_VIDEO_ENCODER, vn,
                    MFT_ENUM_FLAG_SYNCMFT, (UINT32)in.size(), in.data(), (UINT32)out.size(), out.data(), nullptr);
    CStarMftAudioEncoder::GetRegistrationTypes(in, out);
    wchar_t an[] = L"StarPlayer Universal FFmpeg Audio Encoder (AAC/Opus/FLAC)";
    HRESULT hrA = in.empty() || out.empty() ? S_OK :
        MFTRegister(CLSID_StarPlayerMftAudioEncoder, MFT_CATEGORY_AUDIO_ENCODER, an,
                    MFT_ENUM_FLAG_SYNCMFT, (UINT32)in.size(), in.data(), (UINT32)out.size(), out.data(), nullptr);
    CStarMftVideoProcessor::GetRegistrationTypes(in, out);
    wchar_t pn[] = L"StarPlayer FFmpeg Video Processor (scale/color-convert)";
    HRESULT hrP = in.empty() || out.empty() ? S_OK :
        MFTRegister(CLSID_StarPlayerMftVideoProcessor, MFT_CATEGORY_VIDEO_PROCESSOR, pn,
                    MFT_ENUM_FLAG_SYNCMFT, (UINT32)in.size(), in.data(), (UINT32)out.size(), out.data(), nullptr);
    if (FAILED(hrV) || FAILED(hrA) || FAILED(hrP)) {
        wchar_t buf[160];
        swprintf_s(buf, L"MFTRegister encoder failed (Video=0x%08X, Audio=0x%08X, Processor=0x%08X).",
                   (unsigned)hrV, (unsigned)hrA, (unsigned)hrP);
        errOut = buf;
        return false;
    }
#endif
    return true;
}

bool UnregisterMftEncoders() {
#ifndef STARPLAYER_XP
    MFTUnregister(CLSID_StarPlayerMftVideoEncoder);
    MFTUnregister(CLSID_StarPlayerMftAudioEncoder);
    MFTUnregister(CLSID_StarPlayerMftVideoProcessor);
#endif
    UnregisterComClass(SZ_CLSID_MFT_VIDEO_ENCODER);
    UnregisterComClass(SZ_CLSID_MFT_AUDIO_ENCODER);
    UnregisterComClass(SZ_CLSID_MFT_VIDEO_PROCESSOR);
    return true;
}

bool RegisterWicEncoder(const std::wstring& dllPath, std::wstring& errOut) {
    if (!std::filesystem::exists(dllPath)) { errOut = L"Missing StarPlayerShellExt.dll at " + dllPath; return false; }
    HKEY hBase = IsProcessElevated() ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const wchar_t* prefixes[] = { L"SOFTWARE\\Classes\\CLSID\\", L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\" };
    for (const wchar_t* prefix : prefixes) {
        std::wstring key = std::wstring(prefix) + SZ_CLSID_WIC_ENCODER;
        if (!SetStr(hBase, key, nullptr, L"StarPlayer FFmpeg WIC Image Encoder") && prefix == prefixes[0]) {
            errOut = L"Access denied writing WIC encoder CLSID registry key.";
            return false;
        }
        SetStr(hBase, key, L"Author", L"StarPlayer Project");
        SetStr(hBase, key, L"FriendlyName", L"StarPlayer FFmpeg WIC Image Encoder");
        SetStr(hBase, key, L"Description",
               L"FFmpeg WIC encoder: PNG, JPEG, BMP, GIF, TIFF, WebP, AVIF, HEIC/HEIF, JPEG XL, QOI, TGA, OpenEXR, DPX (formats whose FFmpeg encoder exists at runtime)");
        SetStr(hBase, key, L"Version", STARPLAYER_VERSION_WSTR);
        SetStr(hBase, key, L"SpecVersion", L"1.0.0.0");
        SetStr(hBase, key, L"ContainerFormat", SZ_CONTAINER_STAR_FFMPEG);
        SetStr(hBase, key, L"FileExtensions",
               L".png,.jpg,.jpeg,.bmp,.dib,.gif,.tif,.tiff,.webp,.avif,.heic,.heif,.jxl,.qoi,.tga,.exr,.dpx");
        SetStr(hBase, key, L"MimeTypes",
               L"image/png,image/jpeg,image/bmp,image/gif,image/tiff,image/webp,image/avif,image/heic,image/heif,image/jxl,image/qoi,image/x-tga,image/x-exr,image/x-dpx");
        SetDword(hBase, key, L"SupportsAnimation", 1);
        SetDword(hBase, key, L"SupportMultiframe", 1);
        SetDword(hBase, key, L"SupportLossless", 1);
        SetDword(hBase, key, L"ArbitrationPriority", 1);
        SetStr(hBase, key + L"\\InProcServer32", nullptr, dllPath);
        SetStr(hBase, key + L"\\InProcServer32", L"ThreadingModel", L"Both");
        SetStr(hBase, key + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC90F}", nullptr, L""); // 32bppBGRA
        SetStr(hBase, key + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC8D}", nullptr, L""); // 24bppBGR
        std::wstring cat = std::wstring(prefix) + SZ_CATID_WIC_ENCODERS + L"\\Instance\\" + SZ_CLSID_WIC_ENCODER;
        SetStr(hBase, cat, L"CLSID", SZ_CLSID_WIC_ENCODER);
        SetStr(hBase, cat, L"FriendlyName", L"StarPlayer FFmpeg WIC Image Encoder");
    }
    // Per-container alias CLSIDs so IWICImagingFactory::CreateEncoder(containerGuid)
    // can resolve StarPlayer for stock and Star container formats.
    struct Alias { const wchar_t* suffix; const wchar_t* container; const wchar_t* ext; const wchar_t* mime; const wchar_t* label; };
    static const Alias aliases[] = {
        {L"20}", L"{1B7CF5F4-713F-473C-BB0A-715B98E74BFC}", L".png", L"image/png", L"PNG"},
        {L"21}", L"{1B7CF5F5-713F-473C-BB0A-715B98E74BFC}", L".jpg,.jpeg", L"image/jpeg", L"JPEG"},
        {L"22}", L"{1B7CF5F3-713F-473C-BB0A-715B98E74BFC}", L".bmp,.dib", L"image/bmp", L"BMP"},
        {L"23}", L"{1B7CF5F6-713F-473C-BB0A-715B98E74BFC}", L".gif", L"image/gif", L"GIF"},
        {L"24}", L"{1B7CF5F7-713F-473C-BB0A-715B98E74BFC}", L".tif,.tiff", L"image/tiff", L"TIFF"},
        {L"25}", L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C810}", L".webp", L"image/webp", L"WebP"},
        {L"26}", L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C811}", L".avif", L"image/avif", L"AVIF"},
        {L"27}", L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C812}", L".heic,.heif", L"image/heic", L"HEIC"},
        {L"28}", L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C813}", L".jxl", L"image/jxl", L"JPEG XL"},
        {L"29}", L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C814}", L".qoi", L"image/qoi", L"QOI"},
        {L"2A}", L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C815}", L".tga", L"image/x-tga", L"TGA"},
        {L"2B}", L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C816}", L".exr", L"image/x-exr", L"OpenEXR"},
        {L"2C}", L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C817}", L".dpx", L"image/x-dpx", L"DPX"},
    };
    for (const wchar_t* prefix : prefixes) {
        for (const auto& a : aliases) {
            std::wstring clsid = std::wstring(L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C8") + a.suffix;
            std::wstring key = std::wstring(prefix) + clsid;
            std::wstring name = std::wstring(L"StarPlayer FFmpeg WIC ") + a.label + L" Encoder";
            SetStr(hBase, key, nullptr, name);
            SetStr(hBase, key, L"Author", L"StarPlayer Project");
            SetStr(hBase, key, L"FriendlyName", name);
            SetStr(hBase, key, L"Version", STARPLAYER_VERSION_WSTR);
            SetStr(hBase, key, L"SpecVersion", L"1.0.0.0");
            SetStr(hBase, key, L"ContainerFormat", a.container);
            SetStr(hBase, key, L"FileExtensions", a.ext);
            SetStr(hBase, key, L"MimeTypes", a.mime);
            SetDword(hBase, key, L"SupportsAnimation", 1);
            SetDword(hBase, key, L"SupportMultiframe", 1);
            SetDword(hBase, key, L"SupportLossless", 1);
            SetDword(hBase, key, L"ArbitrationPriority", 1);
            SetStr(hBase, key + L"\\InProcServer32", nullptr, dllPath);
            SetStr(hBase, key + L"\\InProcServer32", L"ThreadingModel", L"Both");
            SetStr(hBase, key + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC90F}", nullptr, L"");
            std::wstring cat = std::wstring(prefix) + SZ_CATID_WIC_ENCODERS + L"\\Instance\\" + clsid;
            SetStr(hBase, cat, L"CLSID", clsid);
            SetStr(hBase, cat, L"FriendlyName", name);
        }
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool UnregisterWicEncoder() {
    for (HKEY root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }) {
        for (const wchar_t* prefix : { L"SOFTWARE\\Classes\\CLSID\\", L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\" }) {
            RegDeleteTreeW(root, (std::wstring(prefix) + SZ_CATID_WIC_ENCODERS + L"\\Instance\\" + SZ_CLSID_WIC_ENCODER).c_str());
            RegDeleteTreeW(root, (std::wstring(prefix) + SZ_CLSID_WIC_ENCODER).c_str());
            for (int i = 0x20; i <= 0x2c; i++) {
                wchar_t suffix[8];
                swprintf_s(suffix, L"%02X}", i);
                std::wstring clsid = std::wstring(L"{9B4E2A11-7C3F-4D88-A612-3E91F0B4C8") + suffix;
                RegDeleteTreeW(root, (std::wstring(prefix) + SZ_CATID_WIC_ENCODERS + L"\\Instance\\" + clsid).c_str());
                RegDeleteTreeW(root, (std::wstring(prefix) + clsid).c_str());
            }
        }
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

// ---- Replace modes + stock backup/restore ----
std::wstring StockBackupPath() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? buf : GetAppDirectory();
    return dir + L"\\StarPlayer\\stock-codecs-backup.txt";
}

static void BackupAndDisableStockHandlers(std::wstringstream& log) {
    std::wstring path = StockBackupPath();
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::wofstream out(path.c_str(), std::ios::app);
    int disabled = 0;
    for (const wchar_t* base : { MF_BASE, MF_BASE32 }) {
        auto sweep = [&](const std::wstring& parent) {
            HKEY h = nullptr;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, parent.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return;
            wchar_t sub[256];
            DWORD idx = 0, len = 256;
            std::vector<std::wstring> subs;
            while (RegEnumKeyExW(h, idx++, sub, &len, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
                subs.push_back(sub); len = 256;
            }
            RegCloseKey(h);
            for (const auto& s : subs) {
                if (_wcsicmp(s.c_str(), SZ_CLSID_BYTE_STREAM_HANDLER) == 0 ||
                    _wcsicmp(s.c_str(), SZ_CLSID_SCHEME_HANDLER) == 0) continue;
                std::wstring full = parent + L"\\" + s;
                std::wstring val = GetStr(HKEY_LOCAL_MACHINE, full, nullptr);
                if (out) out << L"HKLM|" << full << L"|@|" << val << L"\n";
                if (RegDeleteTreeW(HKEY_LOCAL_MACHINE, full.c_str()) == ERROR_SUCCESS) disabled++;
            }
        };
        for (const auto& hs : g_byteStreamHandlers) {
            sweep(std::wstring(base) + L"ByteStreamHandlers\\" + hs.ext);
            sweep(std::wstring(base) + L"ByteStreamHandlers\\" + hs.mime);
        }
        for (const wchar_t* scheme : g_schemes)
            sweep(std::wstring(base) + L"SchemeHandlers\\" + scheme);
    }
    log << L"Star Only: backed up and disabled " << disabled
        << L" stock MF byte-stream/scheme handler registration(s). Backup: " << path << L"\r\n";
    log << L"Stock decoder MFTs left registered (no safely reversible documented disable); "
           L"Star decoders compete by registration. System32 MF/WIC DLLs untouched; DRM not replaced.\r\n";
}

bool RestoreStockCodecs(std::wstring& summaryOut) {
    std::wstring path = StockBackupPath();
    std::wifstream in(path.c_str());
    if (!in) { summaryOut = L"No stock codec backup found at " + path; return false; }
    std::wstring line;
    int restored = 0;
    while (std::getline(in, line)) {
        // HKLM|<key>|@|<value>
        size_t p1 = line.find(L'|'), p2 = line.find(L'|', p1 + 1), p3 = line.find(L'|', p2 + 1);
        if (p1 == std::wstring::npos || p2 == std::wstring::npos || p3 == std::wstring::npos) continue;
        std::wstring key = line.substr(p1 + 1, p2 - p1 - 1);
        std::wstring val = line.substr(p3 + 1);
        if (!val.empty() && val.back() == L'\r') val.pop_back();
        if (SetStr(HKEY_LOCAL_MACHINE, key, nullptr, val)) restored++;
    }
    std::wstringstream ss;
    ss << L"Restored " << restored << L" stock MF handler registration(s) from " << path;
    summaryOut = ss.str();
    return restored > 0;
}

bool ApplyReplaceMode(ReplaceMode mode, std::wstring& summaryOut) {
    std::wstringstream ss;
    std::wstring dllPath = GetShellExtDllPath();
    if (mode == ReplaceMode::Stock) {
        UnregisterMfHandlers();
        UnregisterMftEncoders();
        UnregisterHardwareAndSinks();
        UnregisterMftCodecs();
        UnregisterWicEncoder();
        UnregisterWicCodecs();
        std::wstring restored;
        RestoreStockCodecs(restored);
        ss << L"Stock mode: Star MF/WIC codecs unregistered. " << restored;
        summaryOut = ss.str();
        return true;
    }
    bool ok = true;
    std::wstring err;
    if (RegisterWicCodecs(dllPath, err)) ss << L"WIC decoder: INSTALLED\r\n"; else { ss << L"WIC decoder: FAILED (" << err << L")\r\n"; ok = false; }
    err.clear();
    if (RegisterWicEncoder(dllPath, err)) ss << L"WIC encoder: INSTALLED\r\n"; else { ss << L"WIC encoder: FAILED (" << err << L")\r\n"; ok = false; }
    err.clear();
    if (RegisterMftCodecs(dllPath, err)) ss << L"MF decoder MFTs: INSTALLED\r\n"; else { ss << L"MF decoder MFTs: FAILED (" << err << L")\r\n"; ok = false; }
    err.clear();
    if (RegisterMfHandlers(dllPath, err)) ss << L"MF byte-stream + scheme handlers: INSTALLED (" << _countof(g_byteStreamHandlers) << L" containers, " << _countof(g_schemes) << L" schemes)\r\n";
    else { ss << L"MF handlers: FAILED (" << err << L")\r\n"; ok = false; }
    err.clear();
    if (RegisterMftEncoders(dllPath, err)) ss << L"MF encoder + processor MFTs: INSTALLED\r\n"; else { ss << L"MF encoders: FAILED (" << err << L")\r\n"; ok = false; }
    err.clear();
    if (RegisterHardwareAndSinks(dllPath, err)) ss << L"Async hardware MFTs + media sinks: INSTALLED\r\n"; else { ss << L"Hardware MFTs/sinks: FAILED (" << err << L")\r\n"; ok = false; }
    if (mode == ReplaceMode::StarOnly) BackupAndDisableStockHandlers(ss);
    else ss << L"Star Preferred: stock codecs kept as fallback.\r\n";
    summaryOut = ss.str();
    return ok;
}

bool TestMfLive(std::wstring& reportOut) {
    std::wstringstream ss;
    bool any = false;
    HRESULT hrInit = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    ss << L"MFStartup: 0x" << std::hex << (unsigned)hrInit << std::dec << L"\r\n";
    struct Cat { GUID guid; const wchar_t* name; };
    const Cat cats[] = {
        { MFT_CATEGORY_VIDEO_DECODER, L"Video decoders" },
        { MFT_CATEGORY_AUDIO_DECODER, L"Audio decoders" },
        { MFT_CATEGORY_VIDEO_ENCODER, L"Video encoders" },
        { MFT_CATEGORY_AUDIO_ENCODER, L"Audio encoders" },
        { MFT_CATEGORY_VIDEO_PROCESSOR, L"Video processors" },
    };
    for (const auto& cat : cats) {
        IMFActivate** acts = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFTEnumEx(cat.guid, MFT_ENUM_FLAG_ALL, nullptr, nullptr, &acts, &count);
        int star = 0;
        if (SUCCEEDED(hr)) {
            for (UINT32 i = 0; i < count; i++) {
                wchar_t* name = nullptr;
                UINT32 len = 0;
                if (SUCCEEDED(acts[i]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len)) && name) {
                    if (wcsstr(name, L"StarPlayer")) { star++; any = true; ss << L"  " << cat.name << L": " << name << L"\r\n"; }
                    CoTaskMemFree(name);
                }
                acts[i]->Release();
            }
            CoTaskMemFree(acts);
        }
        ss << cat.name << L": " << count << L" total, " << star << L" StarPlayer\r\n";
    }
    // Handler registry check
    int handlers = 0;
    for (const auto& hs : g_byteStreamHandlers) {
        std::wstring key = std::wstring(MF_BASE) + L"ByteStreamHandlers\\" + hs.ext + L"\\" + SZ_CLSID_BYTE_STREAM_HANDLER;
        if (!GetStr(HKEY_LOCAL_MACHINE, key, nullptr).empty()) handlers++;
    }
    ss << L"Byte-stream handler extensions registered: " << handlers << L"/" << _countof(g_byteStreamHandlers) << L"\r\n";
    if (handlers > 0) any = true;
    ss << L"Per-codec MFT families:\r\n" << StarPerCodecReport();
    ss << L"Hardware/async MFTs + sinks (v2.9.0):\r\n" << StarHardwareMftReport();
    if (SUCCEEDED(hrInit)) MFShutdown();
    ss << (any ? L"MF TEST: StarPlayer MF components found (registered; live playback in Movies & TV/Photos not proven by this test)."
               : L"MF TEST: no StarPlayer MF components found. Install codecs first (admin).");
    reportOut = ss.str();
    return any;
}

} // namespace SystemCodecs
