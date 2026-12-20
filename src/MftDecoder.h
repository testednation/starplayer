#pragma once
#include "Common.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <deque>

// ============================================================================
// StarPlayer Native Windows Media Foundation Transform (MFT) Decoders
// ============================================================================
// Exposes StarPlayer's FFmpeg video & audio decoders (HEVC/H.265, AV1, VP9,
// VP8, MPEG-2, MPEG-4, Opus, FLAC, Vorbis, AC-3, E-AC-3, ALAC) to Windows
// Media Foundation applications (Movies & TV, Edge, video editors, WinRT apps).
// ============================================================================

class CStarMftVideoDecoder : public IMFTransform {
private:
    LONG m_cRef;
    std::mutex m_lock;

    ComPtr<IMFMediaType> m_inputType;
    ComPtr<IMFMediaType> m_outputType;
    AVCodecID m_codecId;
    AVCodecContext* m_codecCtx;
    SwsContext* m_swsCtx;
    int m_width;
    int m_height;
    UINT32 m_fpsNum;
    UINT32 m_fpsDen;
    bool m_outputRGB32;
    std::wstring m_familyKey; // v2.8.0 per-codec family (empty=generic)

    struct DecodedVideo {
        AVFrame* frame;
        LONGLONG sampleTime;
        LONGLONG sampleDuration;
    };
    std::deque<DecodedVideo> m_outQueue;

    void CloseDecoder();
    bool OpenDecoderFromInputType(IMFMediaType* pType);
    static AVCodecID MapSubtypeToCodecId(const GUID& subtype);
    static void BuildSupportedInputTypes(std::vector<GUID>& outSubtypes);

public:
    CStarMftVideoDecoder();
    ~CStarMftVideoDecoder();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IMFTransform
    IFACEMETHODIMP GetStreamLimits(DWORD* pdwInputMinimum, DWORD* pdwInputMaximum, DWORD* pdwOutputMinimum, DWORD* pdwOutputMaximum) override;
    IFACEMETHODIMP GetStreamCount(DWORD* pcInputStreams, DWORD* pcOutputStreams) override;
    IFACEMETHODIMP GetStreamIDs(DWORD dwInputIDArraySize, DWORD* pdwInputIDs, DWORD dwOutputIDArraySize, DWORD* pdwOutputIDs) override;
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
    IFACEMETHODIMP ProcessInput(DWORD dwInputStreamID, IMFSample* pSample, DWORD dwFlags) override;
    IFACEMETHODIMP ProcessOutput(DWORD dwFlags, DWORD cOutputBufferCount, MFT_OUTPUT_DATA_BUFFER* pOutputSamples, DWORD* pdwStatus) override;

    static void GetRegistrationTypes(std::vector<MFT_REGISTER_TYPE_INFO>& inTypes, std::vector<MFT_REGISTER_TYPE_INFO>& outTypes);
};

class CStarMftAudioDecoder : public IMFTransform {
private:
    LONG m_cRef;
    std::mutex m_lock;

    ComPtr<IMFMediaType> m_inputType;
    ComPtr<IMFMediaType> m_outputType;
    AVCodecID m_codecId;
    AVCodecContext* m_codecCtx;
    SwrContext* m_swrCtx;
    int m_sampleRate;
    int m_channels;
    bool m_outputFloat;
    std::wstring m_familyKey;

    struct DecodedAudio {
        std::vector<uint8_t> pcm;
        LONGLONG sampleTime;
        LONGLONG sampleDuration;
    };
    std::deque<DecodedAudio> m_outQueue;

    void CloseDecoder();
    bool OpenDecoderFromInputType(IMFMediaType* pType);
    static AVCodecID MapSubtypeToCodecId(const GUID& subtype);
    static void BuildSupportedInputTypes(std::vector<GUID>& outSubtypes);

public:
    CStarMftAudioDecoder();
    ~CStarMftAudioDecoder();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IMFTransform
    IFACEMETHODIMP GetStreamLimits(DWORD* pdwInputMinimum, DWORD* pdwInputMaximum, DWORD* pdwOutputMinimum, DWORD* pdwOutputMaximum) override;
    IFACEMETHODIMP GetStreamCount(DWORD* pcInputStreams, DWORD* pcOutputStreams) override;
    IFACEMETHODIMP GetStreamIDs(DWORD dwInputIDArraySize, DWORD* pdwInputIDs, DWORD dwOutputIDArraySize, DWORD* pdwOutputIDs) override;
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
    IFACEMETHODIMP ProcessInput(DWORD dwInputStreamID, IMFSample* pSample, DWORD dwFlags) override;
    IFACEMETHODIMP ProcessOutput(DWORD dwFlags, DWORD cOutputBufferCount, MFT_OUTPUT_DATA_BUFFER* pOutputSamples, DWORD* pdwStatus) override;

    static void GetRegistrationTypes(std::vector<MFT_REGISTER_TYPE_INFO>& inTypes, std::vector<MFT_REGISTER_TYPE_INFO>& outTypes);
};
