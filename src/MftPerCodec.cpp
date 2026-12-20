// StarPlayer per-codec-family MFT decoders: family table, registration,
// availability probe and disabled-family config. See MftPerCodec.h.
//
// Subtype GUID construction and values mirror MftDecoder.cpp exactly:
// FourCC GUIDs {fourcc,0x0000,0x0010,{0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71}},
// WAVE-tag GUIDs {tag,0x0000,0x0010,{...same tail...}}, and the mfapi.h
// symbols MFVideoFormat_MPEG2 / MFVideoFormat_MPG1 / MFVideoFormat_MP4V /
// MFVideoFormat_M4S2 / MFAudioFormat_Dolby_AC3 / MFAudioFormat_Dolby_DDPlus
// where the generic decoder uses those symbols (note MFVideoFormat_MPEG2
// and MFAudioFormat_Dolby_AC3 are NOT FourCC GUIDs; do not "fix" them).
#include "MftPerCodec.h"

#include <algorithm>
#include <cwctype>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
}

#define STAR_MF_FOURCC_GUID(a,b,c,d) \
    { (DWORD)((BYTE)(a) | ((BYTE)(b) << 8) | ((BYTE)(c) << 16) | ((BYTE)(d) << 24)), \
      0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} }
#define STAR_MF_WAVETAG_GUID(tag) \
    { (DWORD)(tag), 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} }

// Per-family CLSID: {9B4E2A11-7C3F-4D88-A612-3E91F0B4C8xx}
#define STAR_FAMILY_CLSID(xx) \
    { 0x9b4e2a11, 0x7c3f, 0x4d88, {0xa6, 0x12, 0x3e, 0x91, 0xf0, 0xb4, 0xc8, (xx)} }

namespace {

// ---- Video subtype lists (values identical to MftDecoder.cpp) -------------
const GUID kSubH264[]   = { STAR_MF_FOURCC_GUID('H','2','6','4'),
                            STAR_MF_FOURCC_GUID('A','V','C','1') };
const GUID kSubHevc[]   = { STAR_MF_FOURCC_GUID('H','E','V','C'),
                            STAR_MF_FOURCC_GUID('H','V','C','1'),
                            STAR_MF_FOURCC_GUID('H','E','V','1') };
const GUID kSubAv1[]    = { STAR_MF_FOURCC_GUID('A','V','0','1'),
                            STAR_MF_FOURCC_GUID('A','V','I','F') };
const GUID kSubVp9[]    = { STAR_MF_FOURCC_GUID('V','P','9','0') };
const GUID kSubVp8[]    = { STAR_MF_FOURCC_GUID('V','P','8','0') };
// MFVideoFormat_MPEG2 / _MPG1 / _MP4V / _M4S2 are filled in below because
// they are external GUID symbols, not compile-time constants.
GUID kSubMpeg2[2];
GUID kSubMpeg4[9];
const GUID kSubVc1Wmv[] = { STAR_MF_FOURCC_GUID('W','M','V','1'),
                            STAR_MF_FOURCC_GUID('W','M','V','2'),
                            STAR_MF_FOURCC_GUID('W','M','V','3'),
                            STAR_MF_FOURCC_GUID('W','V','C','1') };
const GUID kSubProres[] = { STAR_MF_FOURCC_GUID('a','p','c','h'),
                            STAR_MF_FOURCC_GUID('a','p','c','n'),
                            STAR_MF_FOURCC_GUID('a','p','c','s'),
                            STAR_MF_FOURCC_GUID('a','p','c','o'),
                            STAR_MF_FOURCC_GUID('a','p','4','h'),
                            STAR_MF_FOURCC_GUID('a','p','4','x'),
                            STAR_MF_FOURCC_GUID('a','p','r','h') }; // ProRes RAW
const GUID kSubDnx[]    = { STAR_MF_FOURCC_GUID('A','V','d','n') };
const GUID kSubCineform[] = { STAR_MF_FOURCC_GUID('C','F','H','D') };
const GUID kSubMjpegDv[] = { STAR_MF_FOURCC_GUID('M','J','P','G'),
                             STAR_MF_FOURCC_GUID('d','v','s','d'),
                             STAR_MF_FOURCC_GUID('d','v','h','d'),
                             STAR_MF_FOURCC_GUID('d','v','s','l'),
                             STAR_MF_FOURCC_GUID('m','j','p','2') }; // JPEG 2000
const GUID kSubTheoraDirac[] = { STAR_MF_FOURCC_GUID('T','H','E','O'),
                                 STAR_MF_FOURCC_GUID('d','r','a','c') };
const GUID kSubVvcEvcAvs[] = { STAR_MF_FOURCC_GUID('V','V','C','1'),
                               STAR_MF_FOURCC_GUID('H','2','6','6'),
                               STAR_MF_FOURCC_GUID('E','V','C','1'),
                               STAR_MF_FOURCC_GUID('A','V','S','2'),
                               STAR_MF_FOURCC_GUID('A','V','S','3'),
                               STAR_MF_FOURCC_GUID('L','C','E','V') };
const GUID kSubLegacyVideo[] = {
    STAR_MF_FOURCC_GUID('c','v','i','d'),  // Cinepak
    STAR_MF_FOURCC_GUID('I','V','3','2'),  // Indeo 3
    STAR_MF_FOURCC_GUID('I','V','4','1'),  // Indeo 4
    STAR_MF_FOURCC_GUID('I','V','5','0'),  // Indeo 5
    STAR_MF_FOURCC_GUID('R','V','3','0'),  // RealVideo 3
    STAR_MF_FOURCC_GUID('R','V','4','0'),  // RealVideo 4
    STAR_MF_FOURCC_GUID('B','I','K','i'),  // Bink
    STAR_MF_FOURCC_GUID('V','P','6','F'),  // VP6
    STAR_MF_FOURCC_GUID('H','F','Y','U'),  // HuffYUV
    STAR_MF_FOURCC_GUID('F','F','V','1'),  // FFV1
    STAR_MF_FOURCC_GUID('U','L','Y','2'),  // UtVideo
    STAR_MF_FOURCC_GUID('U','L','Y','0'),
    STAR_MF_FOURCC_GUID('U','L','R','G'),
    STAR_MF_FOURCC_GUID('U','L','R','A'),
    STAR_MF_FOURCC_GUID('W','E','B','P'),
    STAR_MF_FOURCC_GUID('J','X','L',' '),
    STAR_MF_FOURCC_GUID('Q','O','I',' '),
};

// ---- Audio subtype lists (values identical to MftDecoder.cpp) -------------
const GUID kSubAac[]    = { STAR_MF_WAVETAG_GUID(0x1610),
                            STAR_MF_FOURCC_GUID('x','H','E','A') }; // xHE-AAC
const GUID kSubMp3[]    = { STAR_MF_WAVETAG_GUID(0x0055),
                            STAR_MF_WAVETAG_GUID(0x0050) };         // MP2
const GUID kSubOpus[]   = { STAR_MF_WAVETAG_GUID(0x704F) };
const GUID kSubVorbis[] = { { 0x8d2fd10b, 0x5841, 0x4a6b,
                              {0x89, 0x05, 0x58, 0x8f, 0xec, 0x1a, 0xde, 0xd9} } };
const GUID kSubFlac[]   = { STAR_MF_WAVETAG_GUID(0xF1AC) };
const GUID kSubAlac[]   = { STAR_MF_WAVETAG_GUID(0x6C61) };
// MFAudioFormat_Dolby_AC3 / _Dolby_DDPlus filled in below (external symbols).
GUID kSubAc3[6];
const GUID kSubDts[]    = { STAR_MF_WAVETAG_GUID(0x2001) };
const GUID kSubWma[]    = { STAR_MF_WAVETAG_GUID(0x0160),
                            STAR_MF_WAVETAG_GUID(0x0161),
                            STAR_MF_WAVETAG_GUID(0x0162),  // WMA Pro
                            STAR_MF_WAVETAG_GUID(0x0163),  // WMA Lossless
                            STAR_MF_FOURCC_GUID('c','o','o','k') }; // RealAudio
const GUID kSubLosslessAudio[] = { STAR_MF_WAVETAG_GUID(0x4150),  // APE
                                   STAR_MF_WAVETAG_GUID(0x5756),  // WavPack
                                   STAR_MF_WAVETAG_GUID(0x77A1),  // TTA
                                   STAR_MF_FOURCC_GUID('M','P','C','8') };
const GUID kSubDsd[]    = { STAR_MF_FOURCC_GUID('D','S','D',' ') };
const GUID kSubSpeech[] = { STAR_MF_WAVETAG_GUID(0x7361),  // AMR-NB
                            STAR_MF_WAVETAG_GUID(0x7362),  // AMR-WB
                            STAR_MF_WAVETAG_GUID(0xA109),  // Speex
                            STAR_MF_WAVETAG_GUID(0x0002),  // MS ADPCM
                            STAR_MF_WAVETAG_GUID(0x0011),  // IMA ADPCM
                            STAR_MF_WAVETAG_GUID(0x0006),  // A-law
                            STAR_MF_WAVETAG_GUID(0x0007),  // mu-law
                            STAR_MF_WAVETAG_GUID(0x0031) }; // GSM

template <typename T, size_t N>
constexpr int CountOf(const T (&)[N]) { return (int)N; }

// CLSID xx allocated sequentially from 0x30 in table order. DO NOT REORDER.
StarMftFamily g_families[] = {
    // ---- video ----
    { L"h264", L"StarPlayer H.264/AVC Decoder MFT", STAR_FAMILY_CLSID(0x30), true,
      kSubH264, CountOf(kSubH264), "h264" },
    { L"hevc", L"StarPlayer HEVC/H.265 Decoder MFT", STAR_FAMILY_CLSID(0x31), true,
      kSubHevc, CountOf(kSubHevc), "hevc" },
    { L"av1", L"StarPlayer AV1 Decoder MFT", STAR_FAMILY_CLSID(0x32), true,
      kSubAv1, CountOf(kSubAv1), "av1,libdav1d,libaom-av1" },
    { L"vp9", L"StarPlayer VP9 Decoder MFT", STAR_FAMILY_CLSID(0x33), true,
      kSubVp9, CountOf(kSubVp9), "vp9,libvpx-vp9" },
    { L"vp8", L"StarPlayer VP8 Decoder MFT", STAR_FAMILY_CLSID(0x34), true,
      kSubVp8, CountOf(kSubVp8), "vp8,libvpx" },
    { L"mpeg2", L"StarPlayer MPEG-1/2 Video Decoder MFT", STAR_FAMILY_CLSID(0x35), true,
      kSubMpeg2, CountOf(kSubMpeg2), "mpeg2video,mpeg1video" },
    { L"mpeg4", L"StarPlayer MPEG-4/H.263/FLV Decoder MFT", STAR_FAMILY_CLSID(0x36), true,
      kSubMpeg4, CountOf(kSubMpeg4), "mpeg4,msmpeg4v3,msmpeg4v2,h263,flv" },
    { L"vc1-wmv", L"StarPlayer VC-1/WMV Decoder MFT", STAR_FAMILY_CLSID(0x37), true,
      kSubVc1Wmv, CountOf(kSubVc1Wmv), "vc1,wmv3,wmv2,wmv1" },
    { L"prores", L"StarPlayer Apple ProRes Decoder MFT", STAR_FAMILY_CLSID(0x38), true,
      kSubProres, CountOf(kSubProres), "prores,prores_raw" },
    { L"dnx", L"StarPlayer Avid DNxHD/DNxHR Decoder MFT", STAR_FAMILY_CLSID(0x39), true,
      kSubDnx, CountOf(kSubDnx), "dnxhd" },
    { L"cineform", L"StarPlayer GoPro CineForm Decoder MFT", STAR_FAMILY_CLSID(0x3a), true,
      kSubCineform, CountOf(kSubCineform), "cfhd" },
    { L"mjpeg-dv", L"StarPlayer Motion JPEG/DV/JPEG 2000 Decoder MFT", STAR_FAMILY_CLSID(0x3b), true,
      kSubMjpegDv, CountOf(kSubMjpegDv), "mjpeg,dvvideo,jpeg2000" },
    { L"theora-dirac", L"StarPlayer Theora/Dirac Decoder MFT", STAR_FAMILY_CLSID(0x3c), true,
      kSubTheoraDirac, CountOf(kSubTheoraDirac), "theora,dirac" },
    { L"vvc-evc-avs", L"StarPlayer VVC/EVC/AVS/LCEVC Decoder MFT", STAR_FAMILY_CLSID(0x3d), true,
      kSubVvcEvcAvs, CountOf(kSubVvcEvcAvs),
      "vvc,libxevd,evc,avs2,libdavs2,avs3,libuavs3d,lcevc" },
    { L"legacy", L"StarPlayer Legacy/Lossless Video Decoder MFT (Cinepak/Indeo/RealVideo/Bink/HuffYUV/FFV1/UtVideo)",
      STAR_FAMILY_CLSID(0x3e), true,
      kSubLegacyVideo, CountOf(kSubLegacyVideo),
      "cinepak,indeo3,indeo4,indeo5,rv30,rv40,binkvideo,vp6f,huffyuv,ffv1,utvideo,webp,jpegxl,qoi" },
    // ---- audio ----
    { L"aac", L"StarPlayer AAC Decoder MFT", STAR_FAMILY_CLSID(0x3f), false,
      kSubAac, CountOf(kSubAac), "aac" },
    { L"mp3", L"StarPlayer MP3/MP2 Decoder MFT", STAR_FAMILY_CLSID(0x40), false,
      kSubMp3, CountOf(kSubMp3), "mp3float,mp3,mp2float,mp2" },
    { L"opus", L"StarPlayer Opus Decoder MFT", STAR_FAMILY_CLSID(0x41), false,
      kSubOpus, CountOf(kSubOpus), "opus,libopus" },
    { L"vorbis", L"StarPlayer Vorbis Decoder MFT", STAR_FAMILY_CLSID(0x42), false,
      kSubVorbis, CountOf(kSubVorbis), "vorbis,libvorbis" },
    { L"flac", L"StarPlayer FLAC Decoder MFT", STAR_FAMILY_CLSID(0x43), false,
      kSubFlac, CountOf(kSubFlac), "flac" },
    { L"alac", L"StarPlayer Apple Lossless (ALAC) Decoder MFT", STAR_FAMILY_CLSID(0x44), false,
      kSubAlac, CountOf(kSubAlac), "alac" },
    { L"ac3-eac3", L"StarPlayer Dolby AC-3/E-AC-3/TrueHD/AC-4 Decoder MFT", STAR_FAMILY_CLSID(0x45), false,
      kSubAc3, CountOf(kSubAc3), "ac3,eac3,truehd,mlp,ac4,mpegh_3d_audio" },
    { L"dts", L"StarPlayer DTS Decoder MFT", STAR_FAMILY_CLSID(0x46), false,
      kSubDts, CountOf(kSubDts), "dca,dts" },
    { L"wma", L"StarPlayer WMA/RealAudio Decoder MFT", STAR_FAMILY_CLSID(0x47), false,
      kSubWma, CountOf(kSubWma), "wmav1,wmav2,wmapro,wmalossless,cook" },
    { L"lossless", L"StarPlayer Lossless Audio Decoder MFT (APE/WavPack/TTA/Musepack)",
      STAR_FAMILY_CLSID(0x48), false,
      kSubLosslessAudio, CountOf(kSubLosslessAudio), "ape,wavpack,tta,musepack8,musepack7" },
    { L"dsd", L"StarPlayer DSD Decoder MFT", STAR_FAMILY_CLSID(0x49), false,
      kSubDsd, CountOf(kSubDsd), "dsd_msbf,dsd_lsbf,dsd_msbf_planar,dsd_lsbf_planar" },
    { L"speech", L"StarPlayer Speech/Telephony Decoder MFT (AMR/Speex/GSM/ADPCM)",
      STAR_FAMILY_CLSID(0x4a), false,
      kSubSpeech, CountOf(kSubSpeech),
      "amrnb,libopencore_amrnb,amrwb,libopencore_amrwb,speex,adpcm_ms,adpcm_ima_wav,pcm_alaw,pcm_mulaw,gsm_ms" },
};

bool g_externalSubtypesReady = false;

// Fill the subtype slots that come from mfapi.h external GUID symbols.
// Called on every table access; idempotent and cheap after the first call.
// (Not thread-safe against a concurrent first call from two threads writing
// the same values -- benign in practice, same bytes; registration and
// ClassFactory both run after DllMain-era single-threaded setup in the
// hosts this targets. Values written are identical either way.)
void EnsureExternalSubtypes() {
    if (g_externalSubtypesReady) return;
    kSubMpeg2[0] = MFVideoFormat_MPEG2;
    kSubMpeg2[1] = MFVideoFormat_MPG1;
    kSubMpeg4[0] = MFVideoFormat_MP4V;
    kSubMpeg4[1] = MFVideoFormat_M4S2;
    kSubMpeg4[2] = GUID STAR_MF_FOURCC_GUID('X','V','I','D');
    kSubMpeg4[3] = GUID STAR_MF_FOURCC_GUID('D','I','V','X');
    kSubMpeg4[4] = GUID STAR_MF_FOURCC_GUID('D','X','5','0');
    kSubMpeg4[5] = GUID STAR_MF_FOURCC_GUID('M','P','4','3');
    kSubMpeg4[6] = GUID STAR_MF_FOURCC_GUID('M','P','4','2');
    kSubMpeg4[7] = GUID STAR_MF_FOURCC_GUID('H','2','6','3');
    kSubMpeg4[8] = GUID STAR_MF_FOURCC_GUID('F','L','V','1');
    kSubAc3[0] = MFAudioFormat_Dolby_AC3;
    kSubAc3[1] = MFAudioFormat_Dolby_DDPlus;
    kSubAc3[2] = GUID{ 0xeb27cec4, 0x163e, 0x4ca3,
                       {0x8b, 0x74, 0x8e, 0x25, 0xf9, 0x1b, 0x51, 0x7e} }; // TrueHD
    kSubAc3[3] = GUID STAR_MF_FOURCC_GUID('m','l','p','a');  // MLP
    kSubAc3[4] = GUID STAR_MF_FOURCC_GUID('a','c','-','4');  // AC-4
    kSubAc3[5] = GUID STAR_MF_FOURCC_GUID('m','h','a','1');  // MPEG-H
    g_externalSubtypesReady = true;
}

std::wstring LowerKey(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') continue;
        out.push_back((wchar_t)towlower(c));
    }
    return out;
}

bool KeyDisabled(const std::vector<std::wstring>& disabled, const wchar_t* key) {
    std::wstring k = LowerKey(key);
    for (const auto& d : disabled)
        if (LowerKey(d) == k) return true;
    return false;
}

std::wstring ClsidToString(REFCLSID clsid) {
    wchar_t buf[64];
    StringFromGUID2(clsid, buf, (int)_countof(buf));
    return buf;
}

#ifndef STAR_MFT_PERCODEC_NO_MFTREGISTER
bool SetRegStr(HKEY root, const std::wstring& key, const wchar_t* name,
               const std::wstring& val) {
    HKEY h = nullptr;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_WRITE, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(h, name, 0, REG_SZ, (const BYTE*)val.c_str(),
                            (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}

// Mirrors SystemCodecs.cpp RegisterMftCodecs / SystemCodecs27.cpp
// RegisterComClass: native + WOW6432Node CLSID keys, InProcServer32,
// ThreadingModel Both.
void RegisterFamilyComClass(const StarMftFamily& fam, const wchar_t* dllPath) {
    std::wstring clsid = ClsidToString(fam.clsid);
    for (const wchar_t* prefix : { L"SOFTWARE\\Classes\\CLSID\\",
                                   L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\" }) {
        std::wstring key = std::wstring(prefix) + clsid;
        SetRegStr(HKEY_LOCAL_MACHINE, key, nullptr, fam.name);
        SetRegStr(HKEY_LOCAL_MACHINE, key + L"\\InProcServer32", nullptr, dllPath);
        SetRegStr(HKEY_LOCAL_MACHINE, key + L"\\InProcServer32",
                  L"ThreadingModel", L"Both");
    }
}

void UnregisterFamilyComClass(const StarMftFamily& fam) {
    std::wstring clsid = ClsidToString(fam.clsid);
    for (const wchar_t* prefix : { L"SOFTWARE\\Classes\\CLSID\\",
                                   L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\" })
        RegDeleteTreeW(HKEY_LOCAL_MACHINE,
                       (std::wstring(prefix) + clsid).c_str());
}
#endif // STAR_MFT_PERCODEC_NO_MFTREGISTER

thread_local std::wstring g_pendingFamily;
thread_local bool g_pendingFamilySet = false;

} // namespace

const StarMftFamily* StarMftFamilies(int& count) {
    EnsureExternalSubtypes();
    count = CountOf(g_families);
    return g_families;
}

const StarMftFamily* StarMftFamilyByClsid(REFCLSID clsid) {
    int count = 0;
    const StarMftFamily* fams = StarMftFamilies(count);
    for (int i = 0; i < count; i++)
        if (IsEqualGUID(fams[i].clsid, clsid)) return &fams[i];
    return nullptr;
}

const StarMftFamily* StarMftFamilyByKey(const wchar_t* key) {
    if (!key || !*key) return nullptr;
    std::wstring k = LowerKey(key);
    int count = 0;
    const StarMftFamily* fams = StarMftFamilies(count);
    for (int i = 0; i < count; i++)
        if (k == LowerKey(fams[i].key)) return &fams[i];
    return nullptr;
}

bool StarMftFamilyAvailable(const StarMftFamily& family) {
    if (!family.ffmpegCodecNames) return false;
    const char* p = family.ffmpegCodecNames;
    while (*p) {
        const char* comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        while (len && (*p == ' ' || *p == '\t')) { p++; len--; }
        while (len && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
        if (len) {
            char name[64];
            if (len >= sizeof(name)) len = sizeof(name) - 1;
            memcpy(name, p, len);
            name[len] = '\0';
            if (avcodec_find_decoder_by_name(name) != nullptr) return true;
        }
        if (!comma) break;
        p = comma + 1;
    }
    return false;
}

bool StarMftFamilyAcceptsSubtype(const StarMftFamily* family, REFGUID subtype) {
    if (!family) return true; // generic decoder: accept everything
    EnsureExternalSubtypes();
    for (int i = 0; i < family->subtypeCount; i++)
        if (IsEqualGUID(family->subtypes[i], subtype)) return true;
    return false;
}

void StarMftSetPendingFamily(const wchar_t* key) {
    if (key && *key) {
        g_pendingFamily = key;
        g_pendingFamilySet = true;
    } else {
        g_pendingFamily.clear();
        g_pendingFamilySet = false;
    }
}

const wchar_t* StarMftPendingFamily() {
    return g_pendingFamilySet ? g_pendingFamily.c_str() : nullptr;
}

HRESULT StarRegisterPerCodecMfts(const wchar_t* dllPath,
                                 const std::vector<std::wstring>& disabledKeys,
                                 std::wstring& report) {
    report.clear();
#ifdef STAR_MFT_PERCODEC_NO_MFTREGISTER
    (void)dllPath; (void)disabledKeys;
    report = L"per-codec MFT registration unavailable in this build "
             L"(STAR_MFT_PERCODEC_NO_MFTREGISTER, MF shim)\r\n";
    return E_NOTIMPL;
#else
    if (!dllPath || !*dllPath) {
        report = L"StarRegisterPerCodecMfts: empty dllPath\r\n";
        return E_INVALIDARG;
    }
    int count = 0;
    const StarMftFamily* fams = StarMftFamilies(count);
    HRESULT firstFailure = S_OK;
    int registered = 0, skippedDisabled = 0, skippedUnavailable = 0, failed = 0;

    for (int i = 0; i < count; i++) {
        const StarMftFamily& fam = fams[i];
        std::wstring line = fam.key;
        line += L" (";
        line += ClsidToString(fam.clsid);
        line += L"): ";

        if (KeyDisabled(disabledKeys, fam.key)) {
            // Actively remove any stale registration for a disabled family.
            MFTUnregister(fam.clsid);
            UnregisterFamilyComClass(fam);
            line += L"disabled, unregistered\r\n";
            skippedDisabled++;
            report += line;
            continue;
        }
        if (!StarMftFamilyAvailable(fam)) {
            MFTUnregister(fam.clsid);
            UnregisterFamilyComClass(fam);
            line += L"no FFmpeg decoder in this build (";
            // ffmpegCodecNames is ASCII; widen for the report.
            for (const char* p = fam.ffmpegCodecNames; *p; p++)
                line.push_back((wchar_t)(unsigned char)*p);
            line += L"), unregistered\r\n";
            skippedUnavailable++;
            report += line;
            continue;
        }

        RegisterFamilyComClass(fam, dllPath);

        std::vector<MFT_REGISTER_TYPE_INFO> inTypes, outTypes;
        GUID major = fam.video ? MFMediaType_Video : MFMediaType_Audio;
        for (int s = 0; s < fam.subtypeCount; s++)
            inTypes.push_back({ major, fam.subtypes[s] });
        if (fam.video) {
            outTypes.push_back({ MFMediaType_Video, MFVideoFormat_NV12 });
            outTypes.push_back({ MFMediaType_Video, MFVideoFormat_RGB32 });
        } else {
            // Same order as CStarMftAudioDecoder::GetRegistrationTypes.
            outTypes.push_back({ MFMediaType_Audio, MFAudioFormat_Float });
            outTypes.push_back({ MFMediaType_Audio, MFAudioFormat_PCM });
        }

        // MFTRegister takes a non-const LPWSTR name (mirrors SystemCodecs.cpp).
        std::wstring name = fam.name;
        HRESULT hr = MFTRegister(
            fam.clsid,
            fam.video ? MFT_CATEGORY_VIDEO_DECODER : MFT_CATEGORY_AUDIO_DECODER,
            name.data(),
            MFT_ENUM_FLAG_SYNCMFT,
            (UINT32)inTypes.size(), inTypes.data(),
            (UINT32)outTypes.size(), outTypes.data(),
            nullptr);
        if (SUCCEEDED(hr)) {
            line += L"registered\r\n";
            registered++;
        } else {
            wchar_t buf[64];
            swprintf_s(buf, L"MFTRegister failed 0x%08X\r\n", (unsigned)hr);
            line += buf;
            failed++;
            if (SUCCEEDED(firstFailure)) firstFailure = hr;
        }
        report += line;
    }

    wchar_t summary[192];
    swprintf_s(summary,
               L"per-codec MFTs: %d registered, %d disabled, "
               L"%d unavailable in this FFmpeg build, %d failed (of %d families)\r\n",
               registered, skippedDisabled, skippedUnavailable, failed, count);
    report += summary;
    return firstFailure;
#endif
}

HRESULT StarUnregisterPerCodecMfts() {
#ifdef STAR_MFT_PERCODEC_NO_MFTREGISTER
    return E_NOTIMPL;
#else
    int count = 0;
    const StarMftFamily* fams = StarMftFamilies(count);
    for (int i = 0; i < count; i++) {
        MFTUnregister(fams[i].clsid); // not-registered is not an error here
        UnregisterFamilyComClass(fams[i]);
    }
    return S_OK;
#endif
}

std::wstring StarPerCodecReport() {
    std::vector<std::wstring> disabled = StarLoadDisabledMftKeys();
    int count = 0;
    const StarMftFamily* fams = StarMftFamilies(count);
    std::wstring out = L"StarPlayer per-codec MFT decoder families:\r\n";
    for (int i = 0; i < count; i++) {
        const StarMftFamily& fam = fams[i];
        wchar_t buf[512];
        swprintf_s(buf, L"  %-14s %s %s subtypes=%d ffmpeg=%s%s\r\n",
                   fam.key, ClsidToString(fam.clsid).c_str(),
                   fam.video ? L"video" : L"audio", fam.subtypeCount,
                   StarMftFamilyAvailable(fam) ? L"available" : L"MISSING",
                   KeyDisabled(disabled, fam.key) ? L" disabled" : L"");
        out += buf;
        out += L"                 ";
        out += fam.name;
        out += L"\r\n";
    }
    return out;
}

// ---------------------------------------------------------------------------
// Disabled-family config: HKCU\Software\StarPlayer "DisabledMftCodecs"
// ---------------------------------------------------------------------------
namespace {
const wchar_t* kConfigKey = L"Software\\StarPlayer";
const wchar_t* kConfigValue = L"DisabledMftCodecs";
} // namespace

std::vector<std::wstring> StarLoadDisabledMftKeys() {
    std::vector<std::wstring> keys;
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kConfigKey, 0, KEY_READ, &h) != ERROR_SUCCESS)
        return keys;
    DWORD type = 0, size = 0;
    LONG r = RegQueryValueExW(h, kConfigValue, nullptr, &type, nullptr, &size);
    if (r == ERROR_SUCCESS && size > 0 &&
        (type == REG_MULTI_SZ || type == REG_SZ || type == REG_EXPAND_SZ)) {
        std::vector<wchar_t> buf(size / sizeof(wchar_t) + 2, L'\0');
        r = RegQueryValueExW(h, kConfigValue, nullptr, &type,
                             (LPBYTE)buf.data(), &size);
        if (r == ERROR_SUCCESS) {
            if (type == REG_MULTI_SZ) {
                for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
                    std::wstring k = LowerKey(p);
                    if (!k.empty() &&
                        std::find(keys.begin(), keys.end(), k) == keys.end())
                        keys.push_back(k);
                }
            } else { // REG_SZ: comma/semicolon separated
                std::wstring all = buf.data();
                size_t start = 0;
                while (start <= all.size()) {
                    size_t sep = all.find_first_of(L",;", start);
                    std::wstring part = all.substr(
                        start, sep == std::wstring::npos ? sep : sep - start);
                    std::wstring k = LowerKey(part);
                    if (!k.empty() &&
                        std::find(keys.begin(), keys.end(), k) == keys.end())
                        keys.push_back(k);
                    if (sep == std::wstring::npos) break;
                    start = sep + 1;
                }
            }
        }
    }
    RegCloseKey(h);
    return keys;
}

bool StarSaveDisabledMftKeys(const std::vector<std::wstring>& keysIn) {
    std::vector<std::wstring> keys;
    for (const auto& k0 : keysIn) {
        std::wstring k = LowerKey(k0);
        if (!k.empty() && std::find(keys.begin(), keys.end(), k) == keys.end())
            keys.push_back(k);
    }
    HKEY h = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kConfigKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &h,
                        nullptr) != ERROR_SUCCESS)
        return false;
    LONG r;
    if (keys.empty()) {
        r = RegDeleteValueW(h, kConfigValue);
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    } else {
        std::wstring multi;
        for (const auto& k : keys) {
            multi += k;
            multi.push_back(L'\0');
        }
        multi.push_back(L'\0');
        r = RegSetValueExW(h, kConfigValue, 0, REG_MULTI_SZ,
                           (const BYTE*)multi.data(),
                           (DWORD)(multi.size() * sizeof(wchar_t)));
    }
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}
