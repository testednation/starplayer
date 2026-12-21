#pragma once
// ============================================================================
// StarPlayer hardware-aware asynchronous Media Foundation Transforms (v2.9.0)
// ============================================================================
// One async MFT class per hardware decoder family plus one async hardware
// video encoder, wrapping FFmpeg:
//
//   CLSID_StarPlayerHwDecoderH264  {...C850}  H.264/AVC1 -> NV12/RGB32
//   CLSID_StarPlayerHwDecoderHevc  {...C851}  HEVC/HVC1/HEV1 -> NV12/RGB32
//   CLSID_StarPlayerHwDecoderAv1   {...C852}  AV01 -> NV12/RGB32
//   CLSID_StarPlayerHwDecoderVp9   {...C853}  VP90 -> NV12/RGB32
//   CLSID_StarPlayerHwVideoEncoder {...C854}  NV12/RGB32 -> H264/HEVC/AV1/VP9
//                                             via *_nvenc / *_qsv / *_amf
// (CLSID DEFINE_GUIDs live in StarPlayerGUIDs.h, included via Common.h.)
//
// These are true asynchronous MFTs (MF_TRANSFORM_ASYNC=1): the caller must
// set MF_TRANSFORM_ASYNC_UNLOCK=1 on the attributes returned by
// IMFTransform::GetAttributes, then drive the transform from the
// METransformNeedInput / METransformHaveOutput events delivered through
// IMFMediaEventGenerator (the transform QIs to it). A worker thread owns the
// FFmpeg codec; ProcessInput/ProcessOutput only enqueue/dequeue.
//
// Hardware decode is attempted through FFmpeg hwaccel (D3D11VA first, then
// DXVA2): av_hwdevice_ctx_create + a get_format callback that prefers
// AV_PIX_FMT_D3D11 / AV_PIX_FMT_DXVA2_VLD. When the decoded frame really is
// a D3D11 texture on the device the host handed us via
// MFT_MESSAGE_SET_D3D_MANAGER, ProcessOutput wraps it with
// MFCreateDXGISurfaceBuffer (zero copy). In every other case -- no GPU, no
// D3D manager, Wine, hwaccel init failure, RGB32 output -- frames are
// transferred to system memory (av_hwframe_transfer_data) or decoded in
// software and delivered as ordinary NV12/RGB32 samples. The transform
// therefore always works; "hardware" describes the attempt and the
// D3D11-aware surface (MF_SA_D3D11_AWARE=1), not a guarantee. Whether a
// given machine actually decoded on the GPU is reported by
// StarHardwareSelfTest / the transform's own bookkeeping, never assumed.
//
// The hardware encoder only ever uses *_nvenc / *_qsv / *_amf encoders found
// by avcodec_find_encoder_by_name in this FFmpeg build. The *_mf encoders
// (FFmpeg wrapping Media Foundation) are explicitly refused: an MFT must
// not recurse into MF. If no hardware encoder exists for a subtype,
// SetOutputType fails with MF_E_INVALIDMEDIATYPE and the encoder MFT is not
// registered at all when no hardware encoder exists for any subtype.
//
// Registration mirrors MftPerCodec.cpp: HKLM COM CLSID keys (native +
// WOW6432Node, InProcServer32, ThreadingModel Both) plus MFTRegister into
// MFT_CATEGORY_VIDEO_DECODER with MFT_ENUM_FLAG_ASYNCMFT|MFT_ENUM_FLAG_HARDWARE
// (decoders) / MFT_CATEGORY_VIDEO_ENCODER with the same flags (encoder).
// Only families whose FFmpeg decoder/encoder actually exists are registered;
// the rest are actively unregistered so stale entries do not linger.
// ============================================================================

#include "Common.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <string>

// Create a hardware MFT by CLSID (decoder families + hardware encoder).
// Returns S_FALSE (and *ppv=nullptr) when clsid is not one of ours, so the
// class factory can fall through to its other CLSIDs.
HRESULT StarCreateHardwareObject(REFCLSID clsid, REFIID riid, void** ppv);

// Register (enabled=true) or unregister (enabled=false) the hardware MFTs.
// Appends one report line per MFT to `report` (does not clear it: callers
// chain hardware + sink registration into one report). Needs elevation for
// HKLM/MFTRegister, exactly like the per-codec registration. Returns S_OK
// when every available MFT registered (or all unregistered); otherwise the
// first failure HRESULT, with all MFTs still attempted.
HRESULT StarRegisterHardwareMfts(const wchar_t* dllPath, bool enabled,
                                 std::wstring& report);
HRESULT StarUnregisterHardwareMfts(std::wstring& report);

// Persisted enable flag: HKCU\Software\StarPlayer "HardwareMftEnabled"
// (REG_DWORD). Default true when the value is absent.
bool StarLoadHardwareMftEnabled();
bool StarSaveHardwareMftEnabled(bool enabled);

// Human-readable table for --test-mf: per-family CLSID, async/hardware
// flags, FFmpeg decoder availability, hardware encoder names found in this
// FFmpeg build (nvenc/qsv/amf; *_mf noted as refused), enabled state, and
// the media-sink list (from MfSink.h).
std::wstring StarHardwareMftReport();

// Self-test (codec_test / --test-mf): drives the H.264 hardware decoder as
// a real async MFT (attributes + unlock, METransformNeedInput /
// METransformHaveOutput via IMFMediaEventGenerator::GetEvent with a
// timeout, NV12 output sample dimensions/bytes verified) using H.264
// packets demuxed from test_sample.mp4 when present beside the executable /
// in the working directory, else packets from an FFmpeg H.264 encoder; then
// writes MKV + WebM through the IMFMediaSink implementation (MfSink.h) and
// re-opens both with avformat to verify the streams. Appends PASS/FAIL/SKIP
// lines to `report`; returns true when nothing FAILed (SKIP is honest
// "could not run here", e.g. no H.264 encoder and no sample file).
bool StarHardwareSelfTest(std::wstring& report);
