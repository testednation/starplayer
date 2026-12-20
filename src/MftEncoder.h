#pragma once
#include "Common.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <deque>

// ============================================================================
// StarPlayer Media Foundation Transform (MFT) encoders + video processor
// ============================================================================
// Synchronous, one-input/one-output MFTs wrapping FFmpeg encoders:
//   CStarMftVideoEncoder   NV12/RGB32 -> H.264 / HEVC / AV1 / VP9
//   CStarMftAudioEncoder   PCM16/Float -> AAC / Opus / FLAC
//   CStarMftVideoProcessor NV12/RGB32 -> NV12/RGB32 (scale + convert,
//                          optional 90-degree rotation), category
//                          MFT_CATEGORY_VIDEO_PROCESSOR
// The output subtype chosen in SetOutputType selects the codec. Encoder
// availability is probed at runtime (avcodec_find_encoder_by_name for the
// usual external encoders, then avcodec_find_encoder); if the FFmpeg build
// has no encoder for the requested subtype, SetOutputType fails cleanly
// with MF_E_INVALIDMEDIATYPE instead of accepting a type it cannot produce.
// GetOutputAvailableType likewise only advertises subtypes that exist.
// ============================================================================

// CLSIDs are defined in StarPlayerGUIDs.h (parent-owned); extern here so this
// header also compiles before those DEFINE_GUIDs land.
extern const GUID CLSID_StarPlayerMftVideoEncoder;
extern const GUID CLSID_StarPlayerMftAudioEncoder;
extern const GUID CLSID_StarPlayerMftVideoProcessor;

// Shared IMFTransform plumbing (stream counts, type storage, status) so the
// three transforms only implement validation + ProcessInput/ProcessOutput.
class CStarMftBase : public IMFTransform {
protected:
    LONG m_cRef;
    std::mutex m_lock;
    ComPtr<IMFMediaType> m_inputType;
    ComPtr<IMFMediaType> m_outputType;

    CStarMftBase();
    virtual ~CStarMftBase();

    // Hooks implemented by each transform. Called with m_lock held.
    virtual HRESULT ValidateInputType(IMFMediaType* pType) = 0;
    virtual HRESULT ValidateOutputType(IMFMediaType* pType) = 0;
    virtual HRESULT OnInputTypeSet() { return S_OK; }   // after storing
    virtual HRESULT OnOutputTypeSet() { return S_OK; }  // after storing
    virtual void OnTypesCleared() {}
    virtual HRESULT GetAvailableInputType(DWORD dwIndex, IMFMediaType** ppType) = 0;
    virtual HRESULT GetAvailableOutputType(DWORD dwIndex, IMFMediaType** ppType) = 0;
    virtual DWORD OutputSampleSize() { return 0; }      // 0 = variable
    virtual bool OutputReady() = 0;
    virtual bool InputAccepting() { return true; }
    virtual HRESULT OnFlush() { return S_OK; }
    virtual HRESULT OnDrain() { return S_OK; }

    static HRESULT CloneMediaType(IMFMediaType* pType, IMFMediaType** ppClone);
    // Fill pOut[0] with one encoded/processed sample (allocating if needed).
    static HRESULT FillOutputSample(MFT_OUTPUT_DATA_BUFFER* pOut,
                                    const uint8_t* pData, size_t size,
                                    LONGLONG sampleTime, LONGLONG sampleDuration,
                                    bool cleanPoint, bool morePending);

public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    IFACEMETHODIMP GetStreamLimits(DWORD* pdwInputMinimum, DWORD* pdwInputMaximum,
                                   DWORD* pdwOutputMinimum, DWORD* pdwOutputMaximum) override;
    IFACEMETHODIMP GetStreamCount(DWORD* pcInputStreams, DWORD* pcOutputStreams) override;
    IFACEMETHODIMP GetStreamIDs(DWORD dwInputIDArraySize, DWORD* pdwInputIDs,
                                DWORD dwOutputIDArraySize, DWORD* pdwOutputIDs) override;
    IFACEMETHODIMP GetInputStreamInfo(DWORD dwInputStreamID, MFT_INPUT_STREAM_INFO* pStreamInfo) override;
    IFACEMETHODIMP GetOutputStreamInfo(DWORD dwOutputStreamID, MFT_OUTPUT_STREAM_INFO* pStreamInfo) override;
    IFACEMETHODIMP GetAttributes(IMFAttributes** pAttributes) override;
    IFACEMETHODIMP GetInputStreamAttributes(DWORD dwInputStreamID, IMFAttributes** pAttributes) override;
    IFACEMETHODIMP GetOutputStreamAttributes(DWORD dwOutputStreamID, IMFAttributes** pAttributes) override;
    IFACEMETHODIMP DeleteInputStream(DWORD dwStreamID) override;
    IFACEMETHODIMP AddInputStreams(DWORD cStreams, DWORD* adwStreamIDs) override;
    IFACEMETHODIMP GetInputAvailableType(DWORD dwInputStreamID, DWORD dwTypeIndex, IMFMediaType** ppType) override;
    IFACEMETHODIMP GetOutputAvailableType(DWORD dwOutputStreamID, DWORD dwTypeIndex, IMFMediaType** ppType) override;
    IFACEMETHODIMP SetInputType(DWORD dwInputStreamID, IMFMediaType* pType, DWORD dwFlags) override;
    IFACEMETHODIMP SetOutputType(DWORD dwOutputStreamID, IMFMediaType* pType, DWORD dwFlags) override;
    IFACEMETHODIMP GetInputCurrentType(DWORD dwInputStreamID, IMFMediaType** ppType) override;
    IFACEMETHODIMP GetOutputCurrentType(DWORD dwOutputStreamID, IMFMediaType** ppType) override;
    IFACEMETHODIMP GetInputStatus(DWORD dwInputStreamID, DWORD* pdwFlags) override;
    IFACEMETHODIMP GetOutputStatus(DWORD* pdwFlags) override;
    IFACEMETHODIMP SetOutputBounds(LONGLONG hnsLowerBound, LONGLONG hnsUpperBound) override;
    IFACEMETHODIMP ProcessEvent(DWORD dwInputStreamID, IMFMediaEvent* pEvent) override;
    IFACEMETHODIMP ProcessMessage(MFT_MESSAGE_TYPE eMessage, ULONG_PTR ulParam) override;
    // ProcessInput / ProcessOutput remain pure virtual from IMFTransform.
};

struct StarEncodedSample {
    std::vector<uint8_t> data;
    LONGLONG sampleTime;
    LONGLONG sampleDuration;
    bool cleanPoint;
};

class CStarMftVideoEncoder : public CStarMftBase {
private:
    AVCodecID m_codecId;
    AVCodecContext* m_codecCtx;
    SwsContext* m_swsCtx;
    AVFrame* m_frame;           // converted frame handed to the encoder
    int m_inWidth, m_inHeight;
    int m_outWidth, m_outHeight;
    UINT32 m_fpsNum, m_fpsDen;
    UINT32 m_bitrate;
    bool m_inputRGB32;
    int64_t m_frameIndex;       // fallback PTS when samples carry no time
    std::deque<StarEncodedSample> m_outQueue;

    void CloseEncoder();
    HRESULT OpenEncoderIfReady(); // both types set -> (re)open
    HRESULT ReceivePackets();
    static AVCodecID MapSubtypeToCodecId(const GUID& subtype);
    static const AVCodec* FindEncoder(AVCodecID codecId);
    static void BuildSupportedOutputTypes(std::vector<GUID>& outSubtypes);

protected:
    HRESULT ValidateInputType(IMFMediaType* pType) override;
    HRESULT ValidateOutputType(IMFMediaType* pType) override;
    HRESULT OnInputTypeSet() override { return OpenEncoderIfReady(); }
    HRESULT OnOutputTypeSet() override { return OpenEncoderIfReady(); }
    void OnTypesCleared() override { CloseEncoder(); }
    HRESULT GetAvailableInputType(DWORD dwIndex, IMFMediaType** ppType) override;
    HRESULT GetAvailableOutputType(DWORD dwIndex, IMFMediaType** ppType) override;
    bool OutputReady() override { return !m_outQueue.empty(); }
    bool InputAccepting() override { return m_outQueue.size() < 8; }
    HRESULT OnFlush() override;
    HRESULT OnDrain() override;

public:
    CStarMftVideoEncoder();
    ~CStarMftVideoEncoder() override;
    static const GUID& Clsid() { return CLSID_StarPlayerMftVideoEncoder; }
    static const GUID& Category() { return MFT_CATEGORY_VIDEO_ENCODER; }

    IFACEMETHODIMP ProcessInput(DWORD dwInputStreamID, IMFSample* pSample, DWORD dwFlags) override;
    IFACEMETHODIMP ProcessOutput(DWORD dwFlags, DWORD cOutputBufferCount,
                                 MFT_OUTPUT_DATA_BUFFER* pOutputSamples,
                                 DWORD* pdwStatus) override;

    static void GetRegistrationTypes(std::vector<MFT_REGISTER_TYPE_INFO>& inTypes,
                                     std::vector<MFT_REGISTER_TYPE_INFO>& outTypes);
};

class CStarMftAudioEncoder : public CStarMftBase {
private:
    AVCodecID m_codecId;
    AVCodecContext* m_codecCtx;
    SwrContext* m_swrCtx;
    int m_inSampleRate, m_inChannels;
    bool m_inputFloat;
    int m_outSampleRate, m_outChannels;
    UINT32 m_bitrate;
    // PCM staging: encoders with a fixed frame_size (AAC 1024, Opus 960@48k)
    // only accept exactly frame_size samples, so input is buffered here in
    // the encoder's sample format until a full frame is available.
    std::vector<uint8_t> m_staging;   // interleaved or planar per m_stagingPlanar
    bool m_stagingPlanar;
    int m_stagedSamples;              // samples per channel in m_staging
    int64_t m_nextPts100ns;           // running PTS for staged audio
    bool m_havePts;
    std::deque<StarEncodedSample> m_outQueue;

    void CloseEncoder();
    HRESULT OpenEncoderIfReady();
    HRESULT ReceivePackets();
    HRESULT EncodeStaged(bool flushTail);
    static AVCodecID MapSubtypeToCodecId(const GUID& subtype);
    static const AVCodec* FindEncoder(AVCodecID codecId);
    static void BuildSupportedOutputTypes(std::vector<GUID>& outSubtypes);

protected:
    HRESULT ValidateInputType(IMFMediaType* pType) override;
    HRESULT ValidateOutputType(IMFMediaType* pType) override;
    HRESULT OnInputTypeSet() override { return OpenEncoderIfReady(); }
    HRESULT OnOutputTypeSet() override { return OpenEncoderIfReady(); }
    void OnTypesCleared() override { CloseEncoder(); }
    HRESULT GetAvailableInputType(DWORD dwIndex, IMFMediaType** ppType) override;
    HRESULT GetAvailableOutputType(DWORD dwIndex, IMFMediaType** ppType) override;
    bool OutputReady() override { return !m_outQueue.empty(); }
    bool InputAccepting() override { return m_outQueue.size() < 16; }
    HRESULT OnFlush() override;
    HRESULT OnDrain() override;

public:
    CStarMftAudioEncoder();
    ~CStarMftAudioEncoder() override;
    static const GUID& Clsid() { return CLSID_StarPlayerMftAudioEncoder; }
    static const GUID& Category() { return MFT_CATEGORY_AUDIO_ENCODER; }

    IFACEMETHODIMP ProcessInput(DWORD dwInputStreamID, IMFSample* pSample, DWORD dwFlags) override;
    IFACEMETHODIMP ProcessOutput(DWORD dwFlags, DWORD cOutputBufferCount,
                                 MFT_OUTPUT_DATA_BUFFER* pOutputSamples,
                                 DWORD* pdwStatus) override;

    static void GetRegistrationTypes(std::vector<MFT_REGISTER_TYPE_INFO>& inTypes,
                                     std::vector<MFT_REGISTER_TYPE_INFO>& outTypes);
};

// Scale / color-convert / rotate-90 video processor (no codec involved).
// Rotation is requested by setting the output frame size to the transposed
// input size together with MF_MT_VIDEO_ROTATION (90/270) on the output type
// when the SDK defines it, or simply by the transposed size alone.
class CStarMftVideoProcessor : public CStarMftBase {
private:
    SwsContext* m_swsCtx;
    int m_inWidth, m_inHeight;
    int m_outWidth, m_outHeight;
    bool m_inputRGB32;
    bool m_outputRGB32;
    int m_rotation; // 0, 90, 180, 270 (clockwise)
    std::deque<StarEncodedSample> m_outQueue; // processed raw frames

    HRESULT ReadTypes();

protected:
    HRESULT ValidateInputType(IMFMediaType* pType) override;
    HRESULT ValidateOutputType(IMFMediaType* pType) override;
    HRESULT OnInputTypeSet() override { return ReadTypes(); }
    HRESULT OnOutputTypeSet() override { return ReadTypes(); }
    HRESULT GetAvailableInputType(DWORD dwIndex, IMFMediaType** ppType) override;
    HRESULT GetAvailableOutputType(DWORD dwIndex, IMFMediaType** ppType) override;
    DWORD OutputSampleSize() override;
    bool OutputReady() override { return !m_outQueue.empty(); }
    bool InputAccepting() override { return m_outQueue.size() < 4; }
    HRESULT OnFlush() override { m_outQueue.clear(); return S_OK; }

public:
    CStarMftVideoProcessor();
    ~CStarMftVideoProcessor() override;
    static const GUID& Clsid() { return CLSID_StarPlayerMftVideoProcessor; }
    static const GUID& Category() { return MFT_CATEGORY_VIDEO_PROCESSOR; }

    IFACEMETHODIMP ProcessInput(DWORD dwInputStreamID, IMFSample* pSample, DWORD dwFlags) override;
    IFACEMETHODIMP ProcessOutput(DWORD dwFlags, DWORD cOutputBufferCount,
                                 MFT_OUTPUT_DATA_BUFFER* pOutputSamples,
                                 DWORD* pdwStatus) override;

    static void GetRegistrationTypes(std::vector<MFT_REGISTER_TYPE_INFO>& inTypes,
                                     std::vector<MFT_REGISTER_TYPE_INFO>& outTypes);
};
