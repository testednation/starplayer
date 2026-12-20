#include "MftDecoder.h"
#include "MftPerCodec.h"
static void FilterFamilyTypes(std::vector<GUID>& subs, const std::wstring& key) {
    if (key.empty()) return;
    const StarMftFamily* fam = StarMftFamilyByKey(key.c_str());
    if (!fam) return;
    std::vector<GUID> out;
    for (auto& g : subs) if (StarMftFamilyAcceptsSubtype(fam, g)) out.push_back(g);
    subs = out;
}
#include <cstring>

// Explicit FourCC / Media Foundation subtype GUIDs for cross-SDK compatibility
#define STAR_MF_FOURCC_GUID(a,b,c,d) \
    { (DWORD)((BYTE)(a) | ((BYTE)(b) << 8) | ((BYTE)(c) << 16) | ((BYTE)(d) << 24)), \
      0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} }
#define STAR_MF_WAVETAG_GUID(tag) \
    { (DWORD)(tag), 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71} }

// Video FourCC Subtypes (Modern, Next-Gen, Cinema/Pro, Broadcast & Legacy)
static const GUID STAR_MFVideoFormat_H264  = STAR_MF_FOURCC_GUID('H','2','6','4');
static const GUID STAR_MFVideoFormat_AVC1  = STAR_MF_FOURCC_GUID('A','V','C','1');
static const GUID STAR_MFVideoFormat_HEVC  = STAR_MF_FOURCC_GUID('H','E','V','C');
static const GUID STAR_MFVideoFormat_HVC1  = STAR_MF_FOURCC_GUID('H','V','C','1');
static const GUID STAR_MFVideoFormat_HEV1  = STAR_MF_FOURCC_GUID('H','E','V','1');
static const GUID STAR_MFVideoFormat_AV01  = STAR_MF_FOURCC_GUID('A','V','0','1');
static const GUID STAR_MFVideoFormat_VVC1  = STAR_MF_FOURCC_GUID('V','V','C','1');
static const GUID STAR_MFVideoFormat_VP90  = STAR_MF_FOURCC_GUID('V','P','9','0');
static const GUID STAR_MFVideoFormat_VP80  = STAR_MF_FOURCC_GUID('V','P','8','0');
static const GUID STAR_MFVideoFormat_VP6F  = STAR_MF_FOURCC_GUID('V','P','6','F');
static const GUID STAR_MFVideoFormat_THEO  = STAR_MF_FOURCC_GUID('T','H','E','O');
static const GUID STAR_MFVideoFormat_XVID  = STAR_MF_FOURCC_GUID('X','V','I','D');
static const GUID STAR_MFVideoFormat_DIVX  = STAR_MF_FOURCC_GUID('D','I','V','X');
static const GUID STAR_MFVideoFormat_DX50  = STAR_MF_FOURCC_GUID('D','X','5','0');
static const GUID STAR_MFVideoFormat_MP43  = STAR_MF_FOURCC_GUID('M','P','4','3');
static const GUID STAR_MFVideoFormat_MP42  = STAR_MF_FOURCC_GUID('M','P','4','2');
static const GUID STAR_MFVideoFormat_WMV1  = STAR_MF_FOURCC_GUID('W','M','V','1');
static const GUID STAR_MFVideoFormat_WMV2  = STAR_MF_FOURCC_GUID('W','M','V','2');
static const GUID STAR_MFVideoFormat_WMV3  = STAR_MF_FOURCC_GUID('W','M','V','3');
static const GUID STAR_MFVideoFormat_WVC1  = STAR_MF_FOURCC_GUID('W','V','C','1');
static const GUID STAR_MFVideoFormat_H263  = STAR_MF_FOURCC_GUID('H','2','6','3');
static const GUID STAR_MFVideoFormat_FLV1  = STAR_MF_FOURCC_GUID('F','L','V','1');
// Pro / Cinema / Broadcast Codecs
static const GUID STAR_MFVideoFormat_APCH  = STAR_MF_FOURCC_GUID('a','p','c','h'); // Apple ProRes 422 HQ
static const GUID STAR_MFVideoFormat_APCN  = STAR_MF_FOURCC_GUID('a','p','c','n'); // Apple ProRes 422
static const GUID STAR_MFVideoFormat_APCS  = STAR_MF_FOURCC_GUID('a','p','c','s'); // Apple ProRes 422 LT
static const GUID STAR_MFVideoFormat_APCO  = STAR_MF_FOURCC_GUID('a','p','c','o'); // Apple ProRes 422 Proxy
static const GUID STAR_MFVideoFormat_AP4H  = STAR_MF_FOURCC_GUID('a','p','4','h'); // Apple ProRes 4444
static const GUID STAR_MFVideoFormat_AP4X  = STAR_MF_FOURCC_GUID('a','p','4','x'); // Apple ProRes 4444 XQ
static const GUID STAR_MFVideoFormat_AVDN  = STAR_MF_FOURCC_GUID('A','V','d','n'); // Avid DNxHD / DNxHR
static const GUID STAR_MFVideoFormat_CFHD  = STAR_MF_FOURCC_GUID('C','F','H','D'); // GoPro CineForm
static const GUID STAR_MFVideoFormat_MJPG  = STAR_MF_FOURCC_GUID('M','J','P','G'); // Motion JPEG
static const GUID STAR_MFVideoFormat_DVSD  = STAR_MF_FOURCC_GUID('d','v','s','d'); // DV Standard
static const GUID STAR_MFVideoFormat_DVHD  = STAR_MF_FOURCC_GUID('d','v','h','d'); // DVCPRO HD
static const GUID STAR_MFVideoFormat_DVSL  = STAR_MF_FOURCC_GUID('d','v','s','l'); // DVSL
static const GUID STAR_MFVideoFormat_HFYU  = STAR_MF_FOURCC_GUID('H','F','Y','U'); // HuffYUV Lossless
static const GUID STAR_MFVideoFormat_FFV1  = STAR_MF_FOURCC_GUID('F','F','V','1'); // FFV1 Archival Lossless
static const GUID STAR_MFVideoFormat_ULY2  = STAR_MF_FOURCC_GUID('U','L','Y','2'); // UtVideo YUV422
static const GUID STAR_MFVideoFormat_ULY0  = STAR_MF_FOURCC_GUID('U','L','Y','0'); // UtVideo YUV420
static const GUID STAR_MFVideoFormat_ULRG  = STAR_MF_FOURCC_GUID('U','L','R','G'); // UtVideo RGB
static const GUID STAR_MFVideoFormat_ULRA  = STAR_MF_FOURCC_GUID('U','L','R','A'); // UtVideo RGBA
static const GUID STAR_MFVideoFormat_DRAC  = STAR_MF_FOURCC_GUID('d','r','a','c'); // Dirac / VC-2
static const GUID STAR_MFVideoFormat_MJP2  = STAR_MF_FOURCC_GUID('m','j','p','2'); // Motion JPEG 2000
static const GUID STAR_MFVideoFormat_RV30  = STAR_MF_FOURCC_GUID('R','V','3','0'); // RealVideo 3.0
static const GUID STAR_MFVideoFormat_RV40  = STAR_MF_FOURCC_GUID('R','V','4','0'); // RealVideo 4.0
static const GUID STAR_MFVideoFormat_CVID  = STAR_MF_FOURCC_GUID('c','v','i','d'); // Cinepak
static const GUID STAR_MFVideoFormat_IV32  = STAR_MF_FOURCC_GUID('I','V','3','2'); // Intel Indeo 3
static const GUID STAR_MFVideoFormat_IV41  = STAR_MF_FOURCC_GUID('I','V','4','1'); // Intel Indeo 4
static const GUID STAR_MFVideoFormat_IV50  = STAR_MF_FOURCC_GUID('I','V','5','0'); // Intel Indeo 5
static const GUID STAR_MFVideoFormat_BIKI  = STAR_MF_FOURCC_GUID('B','I','K','i'); // Bink Video
// v2.7.0 additions (registered only if FFmpeg has the decoder)
static const GUID STAR_MFVideoFormat_AVS2  = STAR_MF_FOURCC_GUID('A','V','S','2');
static const GUID STAR_MFVideoFormat_AVS3  = STAR_MF_FOURCC_GUID('A','V','S','3');
static const GUID STAR_MFVideoFormat_EVC1  = STAR_MF_FOURCC_GUID('E','V','C','1');
static const GUID STAR_MFVideoFormat_LCEV  = STAR_MF_FOURCC_GUID('L','C','E','V');
static const GUID STAR_MFVideoFormat_APRH  = STAR_MF_FOURCC_GUID('a','p','r','h'); // ProRes RAW
static const GUID STAR_MFVideoFormat_WEBP  = STAR_MF_FOURCC_GUID('W','E','B','P');
static const GUID STAR_MFVideoFormat_JXL   = STAR_MF_FOURCC_GUID('J','X','L',' ');
static const GUID STAR_MFVideoFormat_QOI   = STAR_MF_FOURCC_GUID('Q','O','I',' ');
static const GUID STAR_MFVideoFormat_AVIF  = STAR_MF_FOURCC_GUID('A','V','I','F');
static const GUID STAR_MFVideoFormat_H266  = STAR_MF_FOURCC_GUID('H','2','6','6');

// Audio Subtypes (Lossless, Cinema Surround, Modern & Legacy)
static const GUID STAR_MFAudioFormat_Opus    = STAR_MF_WAVETAG_GUID(0x704F);
static const GUID STAR_MFAudioFormat_FLAC    = STAR_MF_WAVETAG_GUID(0xF1AC);
static const GUID STAR_MFAudioFormat_ALAC    = STAR_MF_WAVETAG_GUID(0x6C61);
static const GUID STAR_MFAudioFormat_Vorbis  = { 0x8d2fd10b, 0x5841, 0x4a6b, {0x89, 0x05, 0x58, 0x8f, 0xec, 0x1a, 0xde, 0xd9} };
static const GUID STAR_MFAudioFormat_DTS     = STAR_MF_WAVETAG_GUID(0x2001);
static const GUID STAR_MFAudioFormat_TrueHD  = { 0xeb27cec4, 0x163e, 0x4ca3, {0x8b, 0x74, 0x8e, 0x25, 0xf9, 0x1b, 0x51, 0x7e} };
static const GUID STAR_MFAudioFormat_MLP     = STAR_MF_FOURCC_GUID('m','l','p','a');
static const GUID STAR_MFAudioFormat_WavPack = STAR_MF_WAVETAG_GUID(0x5756);
static const GUID STAR_MFAudioFormat_APE     = STAR_MF_WAVETAG_GUID(0x4150);
static const GUID STAR_MFAudioFormat_TTA     = STAR_MF_WAVETAG_GUID(0x77A1);
static const GUID STAR_MFAudioFormat_MPC     = STAR_MF_FOURCC_GUID('M','P','C','8');
static const GUID STAR_MFAudioFormat_AAC     = STAR_MF_WAVETAG_GUID(0x1610);
static const GUID STAR_MFAudioFormat_MP3     = STAR_MF_WAVETAG_GUID(0x0055);
static const GUID STAR_MFAudioFormat_MP2     = STAR_MF_WAVETAG_GUID(0x0050);
static const GUID STAR_MFAudioFormat_WMA1    = STAR_MF_WAVETAG_GUID(0x0160);
static const GUID STAR_MFAudioFormat_WMA2    = STAR_MF_WAVETAG_GUID(0x0161);
static const GUID STAR_MFAudioFormat_WMAPro  = STAR_MF_WAVETAG_GUID(0x0162);
static const GUID STAR_MFAudioFormat_WMALoss = STAR_MF_WAVETAG_GUID(0x0163);
static const GUID STAR_MFAudioFormat_AMRNB   = STAR_MF_WAVETAG_GUID(0x7361);
static const GUID STAR_MFAudioFormat_AMRWB   = STAR_MF_WAVETAG_GUID(0x7362);
static const GUID STAR_MFAudioFormat_Speex   = STAR_MF_WAVETAG_GUID(0xA109);
static const GUID STAR_MFAudioFormat_ADPCM   = STAR_MF_WAVETAG_GUID(0x0002);
static const GUID STAR_MFAudioFormat_IMAADPCM= STAR_MF_WAVETAG_GUID(0x0011);
static const GUID STAR_MFAudioFormat_ALAW    = STAR_MF_WAVETAG_GUID(0x0006);
static const GUID STAR_MFAudioFormat_MULAW   = STAR_MF_WAVETAG_GUID(0x0007);
static const GUID STAR_MFAudioFormat_GSM     = STAR_MF_WAVETAG_GUID(0x0031);
static const GUID STAR_MFAudioFormat_COOK    = STAR_MF_FOURCC_GUID('c','o','o','k');
static const GUID STAR_MFAudioFormat_AC4     = STAR_MF_FOURCC_GUID('a','c','-','4');
static const GUID STAR_MFAudioFormat_MPEGH   = STAR_MF_FOURCC_GUID('m','h','a','1');
static const GUID STAR_MFAudioFormat_DSD     = STAR_MF_FOURCC_GUID('D','S','D',' ');
static const GUID STAR_MFAudioFormat_XHEAAC  = STAR_MF_FOURCC_GUID('x','H','E','A');

// ============================================================================
// CStarMftVideoDecoder
// ============================================================================
CStarMftVideoDecoder::CStarMftVideoDecoder()
    : m_cRef(1), m_codecId(AV_CODEC_ID_NONE), m_codecCtx(nullptr), m_swsCtx(nullptr),
      m_width(0), m_height(0), m_fpsNum(30), m_fpsDen(1), m_outputRGB32(false),
      m_familyKey(StarMftPendingFamily() ? StarMftPendingFamily() : L"") {
    DllAddRef();
}

CStarMftVideoDecoder::~CStarMftVideoDecoder() {
    CloseDecoder();
    DllRelease();
}

void CStarMftVideoDecoder::CloseDecoder() {
    for (auto& item : m_outQueue) {
        if (item.frame) av_frame_free(&item.frame);
    }
    m_outQueue.clear();
    if (m_swsCtx) {
        sws_freeContext(m_swsCtx);
        m_swsCtx = nullptr;
    }
    if (m_codecCtx) {
        avcodec_free_context(&m_codecCtx);
        m_codecCtx = nullptr;
    }
}

void CStarMftVideoDecoder::BuildSupportedInputTypes(std::vector<GUID>& outSubtypes) {
    const GUID allCandidates[] = {
        STAR_MFVideoFormat_H264, STAR_MFVideoFormat_AVC1,
        STAR_MFVideoFormat_HEVC, STAR_MFVideoFormat_HVC1, STAR_MFVideoFormat_HEV1,
        STAR_MFVideoFormat_AV01, STAR_MFVideoFormat_VVC1,
        STAR_MFVideoFormat_VP90, STAR_MFVideoFormat_VP80, STAR_MFVideoFormat_VP6F,
        STAR_MFVideoFormat_THEO,
        MFVideoFormat_MPEG2, MFVideoFormat_MPG1,
        MFVideoFormat_MP4V, MFVideoFormat_M4S2,
        STAR_MFVideoFormat_XVID, STAR_MFVideoFormat_DIVX, STAR_MFVideoFormat_DX50,
        STAR_MFVideoFormat_MP43, STAR_MFVideoFormat_MP42,
        STAR_MFVideoFormat_WMV1, STAR_MFVideoFormat_WMV2, STAR_MFVideoFormat_WMV3, STAR_MFVideoFormat_WVC1,
        STAR_MFVideoFormat_H263, STAR_MFVideoFormat_FLV1,
        STAR_MFVideoFormat_APCH, STAR_MFVideoFormat_APCN, STAR_MFVideoFormat_APCS,
        STAR_MFVideoFormat_APCO, STAR_MFVideoFormat_AP4H, STAR_MFVideoFormat_AP4X,
        STAR_MFVideoFormat_AVDN, STAR_MFVideoFormat_CFHD, STAR_MFVideoFormat_MJPG,
        STAR_MFVideoFormat_DVSD, STAR_MFVideoFormat_DVHD, STAR_MFVideoFormat_DVSL,
        STAR_MFVideoFormat_HFYU, STAR_MFVideoFormat_FFV1,
        STAR_MFVideoFormat_ULY2, STAR_MFVideoFormat_ULY0, STAR_MFVideoFormat_ULRG, STAR_MFVideoFormat_ULRA,
        STAR_MFVideoFormat_DRAC, STAR_MFVideoFormat_MJP2,
        STAR_MFVideoFormat_RV30, STAR_MFVideoFormat_RV40,
        STAR_MFVideoFormat_CVID, STAR_MFVideoFormat_IV32, STAR_MFVideoFormat_IV41, STAR_MFVideoFormat_IV50,
        STAR_MFVideoFormat_BIKI,
        STAR_MFVideoFormat_AVS2, STAR_MFVideoFormat_AVS3, STAR_MFVideoFormat_EVC1,
        STAR_MFVideoFormat_LCEV, STAR_MFVideoFormat_APRH, STAR_MFVideoFormat_WEBP,
        STAR_MFVideoFormat_JXL, STAR_MFVideoFormat_QOI, STAR_MFVideoFormat_AVIF,
        STAR_MFVideoFormat_H266
    };
    outSubtypes.clear();
    outSubtypes.reserve(_countof(allCandidates));
    for (const GUID& g : allCandidates) {
        AVCodecID cid = MapSubtypeToCodecId(g);
        if (cid != AV_CODEC_ID_NONE && avcodec_find_decoder(cid) != nullptr) {
            outSubtypes.push_back(g);
        }
    }
}

AVCodecID CStarMftVideoDecoder::MapSubtypeToCodecId(const GUID& s) {
    if (s == STAR_MFVideoFormat_H264 || s == STAR_MFVideoFormat_AVC1) return AV_CODEC_ID_H264;
    if (s == STAR_MFVideoFormat_HEVC || s == STAR_MFVideoFormat_HVC1 || s == STAR_MFVideoFormat_HEV1) return AV_CODEC_ID_HEVC;
    if (s == STAR_MFVideoFormat_AV01) return AV_CODEC_ID_AV1;
#ifdef AV_CODEC_ID_VVC
    if (s == STAR_MFVideoFormat_VVC1) return AV_CODEC_ID_VVC;
#endif
    if (s == STAR_MFVideoFormat_VP90) return AV_CODEC_ID_VP9;
    if (s == STAR_MFVideoFormat_VP80) return AV_CODEC_ID_VP8;
    if (s == STAR_MFVideoFormat_VP6F) return AV_CODEC_ID_VP6F;
    if (s == STAR_MFVideoFormat_THEO) return AV_CODEC_ID_THEORA;
    if (s == MFVideoFormat_MPEG2)     return AV_CODEC_ID_MPEG2VIDEO;
    if (s == MFVideoFormat_MPG1)      return AV_CODEC_ID_MPEG1VIDEO;
    if (s == MFVideoFormat_MP4V || s == MFVideoFormat_M4S2 ||
        s == STAR_MFVideoFormat_XVID || s == STAR_MFVideoFormat_DIVX || s == STAR_MFVideoFormat_DX50) return AV_CODEC_ID_MPEG4;
    if (s == STAR_MFVideoFormat_MP43) return AV_CODEC_ID_MSMPEG4V3;
    if (s == STAR_MFVideoFormat_MP42) return AV_CODEC_ID_MSMPEG4V2;
    if (s == STAR_MFVideoFormat_WMV1) return AV_CODEC_ID_WMV1;
    if (s == STAR_MFVideoFormat_WMV2) return AV_CODEC_ID_WMV2;
    if (s == STAR_MFVideoFormat_WMV3) return AV_CODEC_ID_WMV3;
    if (s == STAR_MFVideoFormat_WVC1) return AV_CODEC_ID_VC1;
    if (s == STAR_MFVideoFormat_H263) return AV_CODEC_ID_H263;
    if (s == STAR_MFVideoFormat_FLV1) return AV_CODEC_ID_FLV1;
    if (s == STAR_MFVideoFormat_APCH || s == STAR_MFVideoFormat_APCN || s == STAR_MFVideoFormat_APCS ||
        s == STAR_MFVideoFormat_APCO || s == STAR_MFVideoFormat_AP4H || s == STAR_MFVideoFormat_AP4X) return AV_CODEC_ID_PRORES;
    if (s == STAR_MFVideoFormat_AVDN) return AV_CODEC_ID_DNXHD;
    if (s == STAR_MFVideoFormat_CFHD) return AV_CODEC_ID_CFHD;
    if (s == STAR_MFVideoFormat_MJPG) return AV_CODEC_ID_MJPEG;
    if (s == STAR_MFVideoFormat_DVSD || s == STAR_MFVideoFormat_DVHD || s == STAR_MFVideoFormat_DVSL) return AV_CODEC_ID_DVVIDEO;
    if (s == STAR_MFVideoFormat_HFYU) return AV_CODEC_ID_HUFFYUV;
    if (s == STAR_MFVideoFormat_FFV1) return AV_CODEC_ID_FFV1;
    if (s == STAR_MFVideoFormat_ULY2 || s == STAR_MFVideoFormat_ULY0 ||
        s == STAR_MFVideoFormat_ULRG || s == STAR_MFVideoFormat_ULRA) return AV_CODEC_ID_UTVIDEO;
    if (s == STAR_MFVideoFormat_DRAC) return AV_CODEC_ID_DIRAC;
    if (s == STAR_MFVideoFormat_MJP2) return AV_CODEC_ID_JPEG2000;
    if (s == STAR_MFVideoFormat_RV30) return AV_CODEC_ID_RV30;
    if (s == STAR_MFVideoFormat_RV40) return AV_CODEC_ID_RV40;
    if (s == STAR_MFVideoFormat_CVID) return AV_CODEC_ID_CINEPAK;
    if (s == STAR_MFVideoFormat_IV32) return AV_CODEC_ID_INDEO3;
    if (s == STAR_MFVideoFormat_IV41) return AV_CODEC_ID_INDEO4;
    if (s == STAR_MFVideoFormat_IV50) return AV_CODEC_ID_INDEO5;
    if (s == STAR_MFVideoFormat_BIKI) return AV_CODEC_ID_BINKVIDEO;
    if (s == STAR_MFVideoFormat_AVS2) return AV_CODEC_ID_AVS2;
    if (s == STAR_MFVideoFormat_AVS3) return AV_CODEC_ID_AVS3;
    if (s == STAR_MFVideoFormat_EVC1) return AV_CODEC_ID_EVC;
    if (s == STAR_MFVideoFormat_LCEV) return AV_CODEC_ID_LCEVC;
    if (s == STAR_MFVideoFormat_APRH) return AV_CODEC_ID_PRORES_RAW;
    if (s == STAR_MFVideoFormat_WEBP) return AV_CODEC_ID_WEBP;
    if (s == STAR_MFVideoFormat_JXL)  return AV_CODEC_ID_JPEGXL;
    if (s == STAR_MFVideoFormat_QOI)  return AV_CODEC_ID_QOI;
    if (s == STAR_MFVideoFormat_AVIF) return AV_CODEC_ID_AV1;
    if (s == STAR_MFVideoFormat_H266) return AV_CODEC_ID_VVC;
    return AV_CODEC_ID_NONE;
}

void CStarMftVideoDecoder::GetRegistrationTypes(std::vector<MFT_REGISTER_TYPE_INFO>& inTypes, std::vector<MFT_REGISTER_TYPE_INFO>& outTypes) {
    inTypes.clear();
    outTypes.clear();
    std::vector<GUID> subs;
    BuildSupportedInputTypes(subs);
    for (const auto& g : subs) {
        MFT_REGISTER_TYPE_INFO ti = { MFMediaType_Video, g };
        inTypes.push_back(ti);
    }
    outTypes.push_back({ MFMediaType_Video, MFVideoFormat_NV12 });
    outTypes.push_back({ MFMediaType_Video, MFVideoFormat_RGB32 });
}

bool CStarMftVideoDecoder::OpenDecoderFromInputType(IMFMediaType* pType) {
    CloseDecoder();
    if (!pType) return false;

    GUID subtype = GUID_NULL;
    if (FAILED(pType->GetGUID(MF_MT_SUBTYPE, &subtype))) return false;
    AVCodecID cid = MapSubtypeToCodecId(subtype);
    if (cid == AV_CODEC_ID_NONE) return false;

    const AVCodec* codec = avcodec_find_decoder(cid);
    if (!codec) return false;

    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) return false;

    UINT32 w = 0, h = 0;
    if (SUCCEEDED(MFGetAttributeSize(pType, MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
        m_width = (int)w;
        m_height = (int)h;
        m_codecCtx->width = m_width;
        m_codecCtx->height = m_height;
    }
    UINT32 fn = 30, fd = 1;
    if (SUCCEEDED(MFGetAttributeRatio(pType, MF_MT_FRAME_RATE, &fn, &fd)) && fn > 0 && fd > 0) {
        m_fpsNum = fn;
        m_fpsDen = fd;
    }

    // Copy extradata (SPS/PPS/VPS/Sequence Header) if present
    UINT32 extraSize = 0;
    const GUID* extraKeys[] = { &MF_MT_MPEG_SEQUENCE_HEADER, &MF_MT_USER_DATA };
    for (const GUID* k : extraKeys) {
        if (SUCCEEDED(pType->GetBlobSize(*k, &extraSize)) && extraSize > 0 && extraSize < 1024 * 1024) {
            m_codecCtx->extradata = (uint8_t*)av_mallocz(extraSize + AV_INPUT_BUFFER_PADDING_SIZE);
            if (m_codecCtx->extradata) {
                if (SUCCEEDED(pType->GetBlob(*k, m_codecCtx->extradata, extraSize, &extraSize))) {
                    m_codecCtx->extradata_size = (int)extraSize;
                } else {
                    av_freep(&m_codecCtx->extradata);
                }
            }
            break;
        }
    }

    m_codecCtx->thread_count = 0; // auto threads
    if (avcodec_open2(m_codecCtx, codec, nullptr) < 0) {
        CloseDecoder();
        return false;
    }
    m_codecId = cid;
    return true;
}

IFACEMETHODIMP CStarMftVideoDecoder::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFTransform)) {
        *ppv = static_cast<IMFTransform*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CStarMftVideoDecoder::AddRef() { return InterlockedIncrement(&m_cRef); }
IFACEMETHODIMP_(ULONG) CStarMftVideoDecoder::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetStreamLimits(DWORD* inMin, DWORD* inMax, DWORD* outMin, DWORD* outMax) {
    if (!inMin || !inMax || !outMin || !outMax) return E_POINTER;
    *inMin = *inMax = *outMin = *outMax = 1;
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetStreamCount(DWORD* pcIn, DWORD* pcOut) {
    if (!pcIn || !pcOut) return E_POINTER;
    *pcIn = 1;
    *pcOut = 1;
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*) { return E_NOTIMPL; }

IFACEMETHODIMP CStarMftVideoDecoder::GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO* pInfo) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pInfo) return E_POINTER;
    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO* pInfo) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pInfo) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER | MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
    int w = (m_width > 0) ? m_width : 1920;
    int h = (m_height > 0) ? m_height : 1080;
    pInfo->cbSize = m_outputRGB32 ? (DWORD)(w * h * 4) : (DWORD)(w * h * 3 / 2);
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetAttributes(IMFAttributes** ppAttr) {
    if (!ppAttr) return E_POINTER;
    *ppAttr = nullptr;
    return E_NOTIMPL;
}
IFACEMETHODIMP CStarMftVideoDecoder::GetInputStreamAttributes(DWORD, IMFAttributes** ppAttr) { if (ppAttr) *ppAttr = nullptr; return E_NOTIMPL; }
IFACEMETHODIMP CStarMftVideoDecoder::GetOutputStreamAttributes(DWORD, IMFAttributes** ppAttr) { if (ppAttr) *ppAttr = nullptr; return E_NOTIMPL; }
IFACEMETHODIMP CStarMftVideoDecoder::DeleteInputStream(DWORD) { return E_NOTIMPL; }
IFACEMETHODIMP CStarMftVideoDecoder::AddInputStreams(DWORD, DWORD*) { return E_NOTIMPL; }

IFACEMETHODIMP CStarMftVideoDecoder::GetInputAvailableType(DWORD id, DWORD idx, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    *ppType = nullptr;
    std::vector<GUID> subs;
    BuildSupportedInputTypes(subs);
    FilterFamilyTypes(subs, m_familyKey);
    if (idx >= subs.size()) return MF_E_NO_MORE_TYPES;

    ComPtr<IMFMediaType> mt;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    mt->SetGUID(MF_MT_SUBTYPE, subs[idx]);
    *ppType = mt.Detach();
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetOutputAvailableType(DWORD id, DWORD idx, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    *ppType = nullptr;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (idx > 1) return MF_E_NO_MORE_TYPES;

    ComPtr<IMFMediaType> mt;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    bool rgb32 = (idx == 1);
    mt->SetGUID(MF_MT_SUBTYPE, rgb32 ? MFVideoFormat_RGB32 : MFVideoFormat_NV12);
    mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (m_width > 0 && m_height > 0) {
        MFSetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, (UINT32)m_width, (UINT32)m_height);
        UINT32 stride = rgb32 ? (UINT32)(m_width * 4) : (UINT32)m_width;
        mt->SetUINT32(MF_MT_DEFAULT_STRIDE, stride);
        mt->SetUINT32(MF_MT_SAMPLE_SIZE, rgb32 ? (UINT32)(m_width * m_height * 4) : (UINT32)(m_width * m_height * 3 / 2));
    }
    MFSetAttributeRatio(mt.Get(), MF_MT_FRAME_RATE, m_fpsNum, m_fpsDen);
    MFSetAttributeRatio(mt.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    *ppType = mt.Detach();
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::SetInputType(DWORD id, IMFMediaType* pType, DWORD dwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!pType) {
        if (!(dwFlags & MFT_SET_TYPE_TEST_ONLY)) {
            m_inputType.Reset();
            CloseDecoder();
        }
        return S_OK;
    }
    GUID major = GUID_NULL, sub = GUID_NULL;
    if (FAILED(pType->GetGUID(MF_MT_MAJOR_TYPE, &major)) || major != MFMediaType_Video) return MF_E_INVALIDMEDIATYPE;
    if (FAILED(pType->GetGUID(MF_MT_SUBTYPE, &sub)) || MapSubtypeToCodecId(sub) == AV_CODEC_ID_NONE) return MF_E_INVALIDMEDIATYPE;
    if (!m_familyKey.empty() && !StarMftFamilyAcceptsSubtype(StarMftFamilyByKey(m_familyKey.c_str()), sub)) return MF_E_INVALIDMEDIATYPE;
    if (dwFlags & MFT_SET_TYPE_TEST_ONLY) return S_OK;

    if (!OpenDecoderFromInputType(pType)) return MF_E_INVALIDMEDIATYPE;
    m_inputType = pType;
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::SetOutputType(DWORD id, IMFMediaType* pType, DWORD dwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!pType) {
        if (!(dwFlags & MFT_SET_TYPE_TEST_ONLY)) m_outputType.Reset();
        return S_OK;
    }
    if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    GUID major = GUID_NULL, sub = GUID_NULL;
    if (FAILED(pType->GetGUID(MF_MT_MAJOR_TYPE, &major)) || major != MFMediaType_Video) return MF_E_INVALIDMEDIATYPE;
    if (FAILED(pType->GetGUID(MF_MT_SUBTYPE, &sub))) return MF_E_INVALIDMEDIATYPE;
    if (sub != MFVideoFormat_NV12 && sub != MFVideoFormat_RGB32) return MF_E_INVALIDMEDIATYPE;
    if (dwFlags & MFT_SET_TYPE_TEST_ONLY) return S_OK;

    m_outputRGB32 = (sub == MFVideoFormat_RGB32);
    m_outputType = pType;
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetInputCurrentType(DWORD id, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    *ppType = m_inputType.Get();
    (*ppType)->AddRef();
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetOutputCurrentType(DWORD id, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    *ppType = m_outputType.Get();
    (*ppType)->AddRef();
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetInputStatus(DWORD id, DWORD* pdwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pdwFlags) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    *pdwFlags = (m_outQueue.size() < 4) ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::GetOutputStatus(DWORD* pdwFlags) {
    if (!pdwFlags) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    *pdwFlags = m_outQueue.empty() ? 0 : MFT_OUTPUT_STATUS_SAMPLE_READY;
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::SetOutputBounds(LONGLONG, LONGLONG) { return E_NOTIMPL; }
IFACEMETHODIMP CStarMftVideoDecoder::ProcessEvent(DWORD, IMFMediaEvent*) { return E_NOTIMPL; }

IFACEMETHODIMP CStarMftVideoDecoder::ProcessMessage(MFT_MESSAGE_TYPE eMessage, ULONG_PTR) {
    std::lock_guard<std::mutex> lock(m_lock);
    if (eMessage == MFT_MESSAGE_COMMAND_FLUSH) {
        for (auto& item : m_outQueue) {
            if (item.frame) av_frame_free(&item.frame);
        }
        m_outQueue.clear();
        if (m_codecCtx) avcodec_flush_buffers(m_codecCtx);
        return S_OK;
    }
    if (eMessage == MFT_MESSAGE_COMMAND_DRAIN) {
        if (m_codecCtx) {
            avcodec_send_packet(m_codecCtx, nullptr);
            while (true) {
                AVFrame* f = av_frame_alloc();
                if (!f) break;
                if (avcodec_receive_frame(m_codecCtx, f) == 0) {
                    m_outQueue.push_back({ f, f->pts, (LONGLONG)0 });
                } else {
                    av_frame_free(&f);
                    break;
                }
            }
        }
        return S_OK;
    }
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::ProcessInput(DWORD id, IMFSample* pSample, DWORD) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pSample) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_codecCtx || !m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (m_outQueue.size() >= 8) return MF_E_NOTACCEPTING;

    ComPtr<IMFMediaBuffer> buf;
    HRESULT hr = pSample->ConvertToContiguousBuffer(&buf);
    if (FAILED(hr)) return hr;

    BYTE* pData = nullptr;
    DWORD curLen = 0;
    hr = buf->Lock(&pData, nullptr, &curLen);
    if (FAILED(hr)) return hr;

    LONGLONG sampleTime = 0, sampleDur = 0;
    pSample->GetSampleTime(&sampleTime);
    pSample->GetSampleDuration(&sampleDur);

    AVPacket* pkt = av_packet_alloc();
    if (pkt && av_new_packet(pkt, (int)curLen) == 0) {
        memcpy(pkt->data, pData, curLen);
        pkt->pts = sampleTime;
        pkt->dts = sampleTime;
        pkt->duration = sampleDur;
        if (avcodec_send_packet(m_codecCtx, pkt) == 0) {
            while (true) {
                AVFrame* f = av_frame_alloc();
                if (!f) break;
                if (avcodec_receive_frame(m_codecCtx, f) == 0) {
                    if (f->width > 0 && f->height > 0) {
                        m_width = f->width;
                        m_height = f->height;
                    }
                    LONGLONG outPts = (f->pts != AV_NOPTS_VALUE) ? f->pts : sampleTime;
                    m_outQueue.push_back({ f, outPts, sampleDur });
                } else {
                    av_frame_free(&f);
                    break;
                }
            }
        }
        av_packet_free(&pkt);
    }

    buf->Unlock();
    return S_OK;
}

IFACEMETHODIMP CStarMftVideoDecoder::ProcessOutput(DWORD, DWORD cOut, MFT_OUTPUT_DATA_BUFFER* pOut, DWORD* pdwStatus) {
    if (!pOut || !pdwStatus || cOut < 1) return E_INVALIDARG;
    *pdwStatus = 0;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_outQueue.empty()) return MF_E_TRANSFORM_NEED_MORE_INPUT;

    DecodedVideo item = m_outQueue.front();
    m_outQueue.pop_front();
    AVFrame* f = item.frame;

    AVPixelFormat dstFmt = m_outputRGB32 ? AV_PIX_FMT_BGRA : AV_PIX_FMT_NV12;
    DWORD neededBytes = m_outputRGB32 ? (DWORD)(f->width * f->height * 4) : (DWORD)(f->width * f->height * 3 / 2);

    ComPtr<IMFSample> sample = pOut[0].pSample;
    if (!sample) {
        if (FAILED(MFCreateSample(&sample))) {
            av_frame_free(&f);
            return E_OUTOFMEMORY;
        }
        ComPtr<IMFMediaBuffer> mb;
        if (FAILED(MFCreateMemoryBuffer(neededBytes, &mb))) {
            av_frame_free(&f);
            return E_OUTOFMEMORY;
        }
        sample->AddBuffer(mb.Get());
        pOut[0].pSample = sample.Get();
        pOut[0].pSample->AddRef();
    }

    ComPtr<IMFMediaBuffer> mb;
    HRESULT hr = sample->ConvertToContiguousBuffer(&mb);
    if (SUCCEEDED(hr)) {
        BYTE* pDst = nullptr;
        DWORD maxLen = 0;
        if (SUCCEEDED(mb->Lock(&pDst, &maxLen, nullptr)) && maxLen >= neededBytes) {
            m_swsCtx = sws_getCachedContext(
                m_swsCtx,
                f->width, f->height, (AVPixelFormat)f->format,
                f->width, f->height, dstFmt,
                SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (m_swsCtx) {
                uint8_t* dstPlanes[4] = {};
                int dstStrides[4] = {};
                if (m_outputRGB32) {
                    dstPlanes[0] = pDst;
                    dstStrides[0] = f->width * 4;
                } else {
                    dstPlanes[0] = pDst;
                    dstPlanes[1] = pDst + (size_t)f->width * (size_t)f->height;
                    dstStrides[0] = f->width;
                    dstStrides[1] = f->width;
                }
                sws_scale(m_swsCtx, f->data, f->linesize, 0, f->height, dstPlanes, dstStrides);
            }
            mb->Unlock();
            mb->SetCurrentLength(neededBytes);
        } else if (pDst) {
            mb->Unlock();
        }
        sample->SetSampleTime(item.sampleTime);
        if (item.sampleDuration > 0) sample->SetSampleDuration(item.sampleDuration);
    }

    av_frame_free(&f);
    pOut[0].dwStatus = m_outQueue.empty() ? 0 : MFT_OUTPUT_DATA_BUFFER_INCOMPLETE;
    return S_OK;
}

// ============================================================================
// CStarMftAudioDecoder
// ============================================================================
CStarMftAudioDecoder::CStarMftAudioDecoder()
    : m_cRef(1), m_codecId(AV_CODEC_ID_NONE), m_codecCtx(nullptr), m_swrCtx(nullptr),
      m_sampleRate(48000), m_channels(2), m_outputFloat(true),
      m_familyKey(StarMftPendingFamily() ? StarMftPendingFamily() : L"") {
    DllAddRef();
}

CStarMftAudioDecoder::~CStarMftAudioDecoder() {
    CloseDecoder();
    DllRelease();
}

void CStarMftAudioDecoder::CloseDecoder() {
    m_outQueue.clear();
    if (m_swrCtx) {
        swr_free(&m_swrCtx);
        m_swrCtx = nullptr;
    }
    if (m_codecCtx) {
        avcodec_free_context(&m_codecCtx);
        m_codecCtx = nullptr;
    }
}

void CStarMftAudioDecoder::BuildSupportedInputTypes(std::vector<GUID>& outSubtypes) {
    const GUID allCandidates[] = {
        STAR_MFAudioFormat_Opus,
        STAR_MFAudioFormat_FLAC,
        STAR_MFAudioFormat_ALAC,
        STAR_MFAudioFormat_Vorbis,
        MFAudioFormat_Dolby_AC3,
        MFAudioFormat_Dolby_DDPlus,
        STAR_MFAudioFormat_TrueHD,
        STAR_MFAudioFormat_MLP,
        STAR_MFAudioFormat_DTS,
        STAR_MFAudioFormat_WavPack,
        STAR_MFAudioFormat_APE,
        STAR_MFAudioFormat_TTA,
        STAR_MFAudioFormat_MPC,
        STAR_MFAudioFormat_AAC,
        STAR_MFAudioFormat_MP3,
        STAR_MFAudioFormat_MP2,
        STAR_MFAudioFormat_WMA1,
        STAR_MFAudioFormat_WMA2,
        STAR_MFAudioFormat_WMAPro,
        STAR_MFAudioFormat_WMALoss,
        STAR_MFAudioFormat_AMRNB,
        STAR_MFAudioFormat_AMRWB,
        STAR_MFAudioFormat_Speex,
        STAR_MFAudioFormat_ADPCM,
        STAR_MFAudioFormat_IMAADPCM,
        STAR_MFAudioFormat_ALAW,
        STAR_MFAudioFormat_MULAW,
        STAR_MFAudioFormat_GSM,
        STAR_MFAudioFormat_COOK, STAR_MFAudioFormat_AC4, STAR_MFAudioFormat_MPEGH,
        STAR_MFAudioFormat_DSD, STAR_MFAudioFormat_XHEAAC
    };
    outSubtypes.clear();
    outSubtypes.reserve(_countof(allCandidates));
    for (const GUID& g : allCandidates) {
        AVCodecID cid = MapSubtypeToCodecId(g);
        if (cid != AV_CODEC_ID_NONE && avcodec_find_decoder(cid) != nullptr) {
            outSubtypes.push_back(g);
        }
    }
}

AVCodecID CStarMftAudioDecoder::MapSubtypeToCodecId(const GUID& s) {
    if (s == STAR_MFAudioFormat_Opus)    return AV_CODEC_ID_OPUS;
    if (s == STAR_MFAudioFormat_FLAC)    return AV_CODEC_ID_FLAC;
    if (s == STAR_MFAudioFormat_ALAC)    return AV_CODEC_ID_ALAC;
    if (s == STAR_MFAudioFormat_Vorbis)  return AV_CODEC_ID_VORBIS;
    if (s == MFAudioFormat_Dolby_AC3)    return AV_CODEC_ID_AC3;
    if (s == MFAudioFormat_Dolby_DDPlus) return AV_CODEC_ID_EAC3;
    if (s == STAR_MFAudioFormat_TrueHD)  return AV_CODEC_ID_TRUEHD;
    if (s == STAR_MFAudioFormat_MLP)     return AV_CODEC_ID_MLP;
    if (s == STAR_MFAudioFormat_DTS)     return AV_CODEC_ID_DTS;
    if (s == STAR_MFAudioFormat_WavPack) return AV_CODEC_ID_WAVPACK;
    if (s == STAR_MFAudioFormat_APE)     return AV_CODEC_ID_APE;
    if (s == STAR_MFAudioFormat_TTA)     return AV_CODEC_ID_TTA;
    if (s == STAR_MFAudioFormat_MPC)     return AV_CODEC_ID_MUSEPACK8;
    if (s == STAR_MFAudioFormat_AAC)     return AV_CODEC_ID_AAC;
    if (s == STAR_MFAudioFormat_MP3)     return AV_CODEC_ID_MP3;
    if (s == STAR_MFAudioFormat_MP2)     return AV_CODEC_ID_MP2;
    if (s == STAR_MFAudioFormat_WMA1)    return AV_CODEC_ID_WMAV1;
    if (s == STAR_MFAudioFormat_WMA2)    return AV_CODEC_ID_WMAV2;
    if (s == STAR_MFAudioFormat_WMAPro)  return AV_CODEC_ID_WMAPRO;
    if (s == STAR_MFAudioFormat_WMALoss) return AV_CODEC_ID_WMALOSSLESS;
    if (s == STAR_MFAudioFormat_AMRNB)   return AV_CODEC_ID_AMR_NB;
    if (s == STAR_MFAudioFormat_AMRWB)   return AV_CODEC_ID_AMR_WB;
    if (s == STAR_MFAudioFormat_Speex)   return AV_CODEC_ID_SPEEX;
    if (s == STAR_MFAudioFormat_ADPCM)   return AV_CODEC_ID_ADPCM_MS;
    if (s == STAR_MFAudioFormat_IMAADPCM)return AV_CODEC_ID_ADPCM_IMA_WAV;
    if (s == STAR_MFAudioFormat_ALAW)    return AV_CODEC_ID_PCM_ALAW;
    if (s == STAR_MFAudioFormat_MULAW)   return AV_CODEC_ID_PCM_MULAW;
    if (s == STAR_MFAudioFormat_GSM)     return AV_CODEC_ID_GSM_MS;
    if (s == STAR_MFAudioFormat_COOK)    return AV_CODEC_ID_COOK;
    if (s == STAR_MFAudioFormat_AC4)     return AV_CODEC_ID_AC4;
    if (s == STAR_MFAudioFormat_MPEGH)   return AV_CODEC_ID_MPEGH_3D_AUDIO;
    if (s == STAR_MFAudioFormat_DSD)     return AV_CODEC_ID_DSD_MSBF;
    if (s == STAR_MFAudioFormat_XHEAAC)  return AV_CODEC_ID_AAC;
    return AV_CODEC_ID_NONE;
}

void CStarMftAudioDecoder::GetRegistrationTypes(std::vector<MFT_REGISTER_TYPE_INFO>& inTypes, std::vector<MFT_REGISTER_TYPE_INFO>& outTypes) {
    inTypes.clear();
    outTypes.clear();
    std::vector<GUID> subs;
    BuildSupportedInputTypes(subs);
    for (const auto& g : subs) {
        MFT_REGISTER_TYPE_INFO ti = { MFMediaType_Audio, g };
        inTypes.push_back(ti);
    }
    outTypes.push_back({ MFMediaType_Audio, MFAudioFormat_Float });
    outTypes.push_back({ MFMediaType_Audio, MFAudioFormat_PCM });
}

bool CStarMftAudioDecoder::OpenDecoderFromInputType(IMFMediaType* pType) {
    CloseDecoder();
    if (!pType) return false;

    GUID subtype = GUID_NULL;
    if (FAILED(pType->GetGUID(MF_MT_SUBTYPE, &subtype))) return false;
    AVCodecID cid = MapSubtypeToCodecId(subtype);
    if (cid == AV_CODEC_ID_NONE) return false;

    const AVCodec* codec = avcodec_find_decoder(cid);
    if (!codec) return false;

    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) return false;

    UINT32 sr = 48000, ch = 2;
    pType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr);
    pType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
    m_sampleRate = (sr > 0) ? (int)sr : 48000;
    m_channels = (ch > 0 && ch <= 8) ? (int)ch : 2;
    m_codecCtx->sample_rate = m_sampleRate;
    av_channel_layout_default(&m_codecCtx->ch_layout, m_channels);

    UINT32 extraSize = 0;
    if (SUCCEEDED(pType->GetBlobSize(MF_MT_USER_DATA, &extraSize)) && extraSize > 0 && extraSize < 1024 * 1024) {
        m_codecCtx->extradata = (uint8_t*)av_mallocz(extraSize + AV_INPUT_BUFFER_PADDING_SIZE);
        if (m_codecCtx->extradata) {
            if (SUCCEEDED(pType->GetBlob(MF_MT_USER_DATA, m_codecCtx->extradata, extraSize, &extraSize))) {
                m_codecCtx->extradata_size = (int)extraSize;
            } else {
                av_freep(&m_codecCtx->extradata);
            }
        }
    }

    if (avcodec_open2(m_codecCtx, codec, nullptr) < 0) {
        CloseDecoder();
        return false;
    }
    m_codecId = cid;
    return true;
}

IFACEMETHODIMP CStarMftAudioDecoder::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFTransform)) {
        *ppv = static_cast<IMFTransform*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CStarMftAudioDecoder::AddRef() { return InterlockedIncrement(&m_cRef); }
IFACEMETHODIMP_(ULONG) CStarMftAudioDecoder::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarMftAudioDecoder::GetStreamLimits(DWORD* a, DWORD* b, DWORD* c, DWORD* d) {
    if (!a || !b || !c || !d) return E_POINTER;
    *a = *b = *c = *d = 1;
    return S_OK;
}
IFACEMETHODIMP CStarMftAudioDecoder::GetStreamCount(DWORD* a, DWORD* b) {
    if (!a || !b) return E_POINTER;
    *a = *b = 1;
    return S_OK;
}
IFACEMETHODIMP CStarMftAudioDecoder::GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*) { return E_NOTIMPL; }
IFACEMETHODIMP CStarMftAudioDecoder::GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO* pInfo) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pInfo) return E_POINTER;
    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES;
    return S_OK;
}
IFACEMETHODIMP CStarMftAudioDecoder::GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO* pInfo) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pInfo) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->dwFlags = MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    pInfo->cbSize = (DWORD)(m_sampleRate * m_channels * (m_outputFloat ? 4 : 2) / 10);
    return S_OK;
}
IFACEMETHODIMP CStarMftAudioDecoder::GetAttributes(IMFAttributes** p) { if (p) *p = nullptr; return E_NOTIMPL; }
IFACEMETHODIMP CStarMftAudioDecoder::GetInputStreamAttributes(DWORD, IMFAttributes** p) { if (p) *p = nullptr; return E_NOTIMPL; }
IFACEMETHODIMP CStarMftAudioDecoder::GetOutputStreamAttributes(DWORD, IMFAttributes** p) { if (p) *p = nullptr; return E_NOTIMPL; }
IFACEMETHODIMP CStarMftAudioDecoder::DeleteInputStream(DWORD) { return E_NOTIMPL; }
IFACEMETHODIMP CStarMftAudioDecoder::AddInputStreams(DWORD, DWORD*) { return E_NOTIMPL; }

IFACEMETHODIMP CStarMftAudioDecoder::GetInputAvailableType(DWORD id, DWORD idx, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    *ppType = nullptr;
    std::vector<GUID> subs;
    BuildSupportedInputTypes(subs);
    FilterFamilyTypes(subs, m_familyKey);
    if (idx >= subs.size()) return MF_E_NO_MORE_TYPES;

    ComPtr<IMFMediaType> mt;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    mt->SetGUID(MF_MT_SUBTYPE, subs[idx]);
    *ppType = mt.Detach();
    return S_OK;
}

IFACEMETHODIMP CStarMftAudioDecoder::GetOutputAvailableType(DWORD id, DWORD idx, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    *ppType = nullptr;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (idx > 1) return MF_E_NO_MORE_TYPES;

    ComPtr<IMFMediaType> mt;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;
    bool isFloat = (idx == 0);
    UINT32 bits = isFloat ? 32 : 16;
    UINT32 blockAlign = (UINT32)m_channels * (bits / 8);
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    mt->SetGUID(MF_MT_SUBTYPE, isFloat ? MFAudioFormat_Float : MFAudioFormat_PCM);
    mt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)m_channels);
    mt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)m_sampleRate);
    mt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, bits);
    mt->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, blockAlign);
    mt->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32)m_sampleRate * blockAlign);
    mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    *ppType = mt.Detach();
    return S_OK;
}

IFACEMETHODIMP CStarMftAudioDecoder::SetInputType(DWORD id, IMFMediaType* pType, DWORD dwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!pType) {
        if (!(dwFlags & MFT_SET_TYPE_TEST_ONLY)) {
            m_inputType.Reset();
            CloseDecoder();
        }
        return S_OK;
    }
    GUID major = GUID_NULL, sub = GUID_NULL;
    if (FAILED(pType->GetGUID(MF_MT_MAJOR_TYPE, &major)) || major != MFMediaType_Audio) return MF_E_INVALIDMEDIATYPE;
    if (FAILED(pType->GetGUID(MF_MT_SUBTYPE, &sub)) || MapSubtypeToCodecId(sub) == AV_CODEC_ID_NONE) return MF_E_INVALIDMEDIATYPE;
    if (!m_familyKey.empty() && !StarMftFamilyAcceptsSubtype(StarMftFamilyByKey(m_familyKey.c_str()), sub)) return MF_E_INVALIDMEDIATYPE;
    if (dwFlags & MFT_SET_TYPE_TEST_ONLY) return S_OK;

    if (!OpenDecoderFromInputType(pType)) return MF_E_INVALIDMEDIATYPE;
    m_inputType = pType;
    return S_OK;
}

IFACEMETHODIMP CStarMftAudioDecoder::SetOutputType(DWORD id, IMFMediaType* pType, DWORD dwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!pType) {
        if (!(dwFlags & MFT_SET_TYPE_TEST_ONLY)) m_outputType.Reset();
        return S_OK;
    }
    if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    GUID major = GUID_NULL, sub = GUID_NULL;
    if (FAILED(pType->GetGUID(MF_MT_MAJOR_TYPE, &major)) || major != MFMediaType_Audio) return MF_E_INVALIDMEDIATYPE;
    if (FAILED(pType->GetGUID(MF_MT_SUBTYPE, &sub))) return MF_E_INVALIDMEDIATYPE;
    if (sub != MFAudioFormat_Float && sub != MFAudioFormat_PCM) return MF_E_INVALIDMEDIATYPE;
    if (dwFlags & MFT_SET_TYPE_TEST_ONLY) return S_OK;

    m_outputFloat = (sub == MFAudioFormat_Float);
    m_outputType = pType;
    if (m_swrCtx) { swr_free(&m_swrCtx); m_swrCtx = nullptr; }
    return S_OK;
}

IFACEMETHODIMP CStarMftAudioDecoder::GetInputCurrentType(DWORD id, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_inputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    *ppType = m_inputType.Get();
    (*ppType)->AddRef();
    return S_OK;
}
IFACEMETHODIMP CStarMftAudioDecoder::GetOutputCurrentType(DWORD id, IMFMediaType** ppType) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!ppType) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;
    *ppType = m_outputType.Get();
    (*ppType)->AddRef();
    return S_OK;
}
IFACEMETHODIMP CStarMftAudioDecoder::GetInputStatus(DWORD id, DWORD* pdwFlags) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pdwFlags) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    *pdwFlags = (m_outQueue.size() < 8) ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
    return S_OK;
}
IFACEMETHODIMP CStarMftAudioDecoder::GetOutputStatus(DWORD* pdwFlags) {
    if (!pdwFlags) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    *pdwFlags = m_outQueue.empty() ? 0 : MFT_OUTPUT_STATUS_SAMPLE_READY;
    return S_OK;
}
IFACEMETHODIMP CStarMftAudioDecoder::SetOutputBounds(LONGLONG, LONGLONG) { return E_NOTIMPL; }
IFACEMETHODIMP CStarMftAudioDecoder::ProcessEvent(DWORD, IMFMediaEvent*) { return E_NOTIMPL; }

IFACEMETHODIMP CStarMftAudioDecoder::ProcessMessage(MFT_MESSAGE_TYPE eMessage, ULONG_PTR) {
    std::lock_guard<std::mutex> lock(m_lock);
    if (eMessage == MFT_MESSAGE_COMMAND_FLUSH) {
        m_outQueue.clear();
        if (m_codecCtx) avcodec_flush_buffers(m_codecCtx);
    }
    return S_OK;
}

IFACEMETHODIMP CStarMftAudioDecoder::ProcessInput(DWORD id, IMFSample* pSample, DWORD) {
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    if (!pSample) return E_POINTER;
    std::lock_guard<std::mutex> lock(m_lock);
    if (!m_codecCtx || !m_outputType) return MF_E_TRANSFORM_TYPE_NOT_SET;

    ComPtr<IMFMediaBuffer> buf;
    HRESULT hr = pSample->ConvertToContiguousBuffer(&buf);
    if (FAILED(hr)) return hr;

    BYTE* pData = nullptr;
    DWORD curLen = 0;
    hr = buf->Lock(&pData, nullptr, &curLen);
    if (FAILED(hr)) return hr;

    LONGLONG sampleTime = 0;
    pSample->GetSampleTime(&sampleTime);

    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    if (pkt && frame && av_new_packet(pkt, (int)curLen) == 0) {
        memcpy(pkt->data, pData, curLen);
        pkt->pts = sampleTime;
        if (avcodec_send_packet(m_codecCtx, pkt) == 0) {
            while (avcodec_receive_frame(m_codecCtx, frame) == 0) {
                AVSampleFormat dstFmt = m_outputFloat ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16;
                int bytesPerSample = m_outputFloat ? 4 : 2;
                if (!m_swrCtx) {
                    AVChannelLayout outLayout;
                    av_channel_layout_default(&outLayout, m_channels);
                    swr_alloc_set_opts2(&m_swrCtx, &outLayout, dstFmt, m_sampleRate,
                                        &frame->ch_layout, (AVSampleFormat)frame->format, frame->sample_rate, 0, nullptr);
                    swr_init(m_swrCtx);
                    av_channel_layout_uninit(&outLayout);
                }
                if (m_swrCtx) {
                    int outSamples = (int)av_rescale_rnd(
                        swr_get_delay(m_swrCtx, frame->sample_rate) + frame->nb_samples,
                        m_sampleRate, frame->sample_rate, AV_ROUND_UP);
                    if (outSamples > 0) {
                        std::vector<uint8_t> pcm((size_t)outSamples * (size_t)m_channels * (size_t)bytesPerSample);
                        uint8_t* outArr[1] = { pcm.data() };
                        int conv = swr_convert(m_swrCtx, outArr, outSamples, (const uint8_t**)frame->data, frame->nb_samples);
                        if (conv > 0) {
                            pcm.resize((size_t)conv * (size_t)m_channels * (size_t)bytesPerSample);
                            LONGLONG dur = (LONGLONG)((double)conv * 10000000.0 / (double)m_sampleRate);
                            LONGLONG pts = (frame->pts != AV_NOPTS_VALUE) ? frame->pts : sampleTime;
                            m_outQueue.push_back({ std::move(pcm), pts, dur });
                        }
                    }
                }
            }
        }
    }
    if (frame) av_frame_free(&frame);
    if (pkt) av_packet_free(&pkt);
    buf->Unlock();
    return S_OK;
}

IFACEMETHODIMP CStarMftAudioDecoder::ProcessOutput(DWORD, DWORD cOut, MFT_OUTPUT_DATA_BUFFER* pOut, DWORD* pdwStatus) {
    if (!pOut || !pdwStatus || cOut < 1) return E_INVALIDARG;
    *pdwStatus = 0;
    std::lock_guard<std::mutex> lock(m_lock);
    if (m_outQueue.empty()) return MF_E_TRANSFORM_NEED_MORE_INPUT;

    DecodedAudio item = std::move(m_outQueue.front());
    m_outQueue.pop_front();

    ComPtr<IMFSample> sample = pOut[0].pSample;
    if (!sample) {
        if (FAILED(MFCreateSample(&sample))) return E_OUTOFMEMORY;
        ComPtr<IMFMediaBuffer> mb;
        if (FAILED(MFCreateMemoryBuffer((DWORD)item.pcm.size(), &mb))) return E_OUTOFMEMORY;
        sample->AddBuffer(mb.Get());
        pOut[0].pSample = sample.Get();
        pOut[0].pSample->AddRef();
    }

    ComPtr<IMFMediaBuffer> mb;
    if (SUCCEEDED(sample->ConvertToContiguousBuffer(&mb))) {
        BYTE* pDst = nullptr;
        DWORD maxLen = 0;
        if (SUCCEEDED(mb->Lock(&pDst, &maxLen, nullptr)) && maxLen >= item.pcm.size()) {
            memcpy(pDst, item.pcm.data(), item.pcm.size());
            mb->Unlock();
            mb->SetCurrentLength((DWORD)item.pcm.size());
        } else if (pDst) {
            mb->Unlock();
        }
        sample->SetSampleTime(item.sampleTime);
        sample->SetSampleDuration(item.sampleDuration);
    }

    pOut[0].dwStatus = m_outQueue.empty() ? 0 : MFT_OUTPUT_DATA_BUFFER_INCOMPLETE;
    return S_OK;
}
