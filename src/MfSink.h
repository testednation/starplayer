#pragma once
// ============================================================================
// StarPlayer Media Foundation media sinks (v2.9.0)
// ============================================================================
// IMFMediaSink + IMFStreamSink + IMFFinalizableMediaSink implementations
// muxing with FFmpeg (avformat), one CLSID per container:
//
//   CLSID_StarPlayerSinkMkv      {...C855}  Matroska   (.mkv,  "matroska")
//   CLSID_StarPlayerSinkWebm     {...C856}  WebM       (.webm, "webm")
//   CLSID_StarPlayerSinkMp4      {...C857}  MP4        (.mp4,  "mp4")
//   CLSID_StarPlayerSinkMov      {...C858}  QuickTime  (.mov,  "mov")
//   CLSID_StarPlayerSinkAvi      {...C859}  AVI        (.avi,  "avi")
//   CLSID_StarPlayerSinkOgg      {...C85A}  Ogg        (.ogg,  "ogg")
//   CLSID_StarPlayerSinkAsf      {...C85B}  ASF/WMV    (.asf,  "asf")
//   CLSID_StarPlayerSinkActivate {...C85C}  generic IMFActivate (below)
// (CLSID DEFINE_GUIDs live in StarPlayerGUIDs.h, included via Common.h.)
//
// A sink created directly from a container CLSID still needs an output:
// set it through the IMFAttributes the sink itself exposes (the sink QIs to
// IMFAttributes) or, preferably, through the IMFActivate:
//
//   IMFActivate* act;  // CLSID_StarPlayerSinkActivate (or a container CLSID,
//                      // which also creates an activate preset to it)
//   act->SetString(STAR_MF_SINK_OUTPUT_URL, L"C:\\out\\movie.mkv");
//   act->SetString(STAR_MF_SINK_CONTAINER, L"mkv");       // optional
//   act->SetUnknown(STAR_MF_SINK_OUTPUT_BYTE_STREAM, byteStream); // optional
//   act->ActivateObject(IID_IMFMediaSink, (void**)&sink);
//
// Container resolution order: STAR_MF_SINK_CONTAINER, then the preset from
// the CLSID, then the output URL extension, then Matroska. When an
// IMFByteStream is supplied it is used as the AVIO output (custom IO) and
// the URL (if any) only hints the container.
//
// Stream model: AddStreamSink(id, mediaType) creates a stream sink whose
// IMFMediaTypeHandler accepts that type (SetCurrentMediaType may replace it
// before the header is written). The header is written lazily on the first
// ProcessSample (or BeginFinalize), so all streams must be added before
// samples flow -- the usual MF sink contract. Samples are handled per
// stream as:
//   * compressed subtype (H264/HEVC/AV1/VP9/VP8/MPEG4/AAC/Opus/Vorbis/
//     FLAC/MP3/AC3/...): stream-copied; extradata comes from
//     MF_MT_MPEG_SEQUENCE_HEADER / MF_MT_USER_DATA on the media type, DTS
//     is synthesized monotonically from PTS like the MF shim's SinkWriter.
//   * raw video (NV12/RGB32): encoded. Codec by container: WebM -> VP9
//     (libvpx-vp9) else VP8; Ogg -> Theora if present else VP8-in-Ogg is
//     not valid so it fails cleanly; ASF -> WMV3 if an encoder exists else
//     MPEG-4; everything else H.264 (libx264/libopenh264) with native
//     MPEG-4 fallback. Hardware encoders are NOT used here (that is the
//     hardware encoder MFT's job; feed its output as compressed samples).
//   * raw audio (PCM16/Float): encoded. WebM/Ogg -> Opus (libopus/native
//     opus) else Vorbis; ASF -> WMA if present else AAC-in-ASF fails
//     cleanly... in practice AAC; everything else AAC (native) with
//     MP3 (libmp3lame) fallback for AVI.
// The *_mf encoders are never used (an MF sink must not recurse into MF).
// If no encoder exists for the chosen codec, ProcessSample/BeginFinalize
// fails with MF_E_INVALIDMEDIATYPE instead of writing a broken file.
//
// Finalize: IMFFinalizableMediaSink::BeginFinalize/EndFinalize flushes the
// encoders and writes the trailer (synchronously; the async callback, when
// given, is invoked before BeginFinalize returns). Shutdown() also writes
// the trailer best-effort if samples were processed and finalize never ran,
// so a forgotten finalize does not leave a header-only file. Presentation
// clock: stored and reported; IMFClockStateSink callbacks are accepted and
// recorded (muxing is timestamp-driven, the clock does not gate samples).
// Stream-sink events: MEStreamSinkStarted/Stopped/Paused/ScrubSampleComplete
// style notifications are queued on each stream sink's event generator;
// PlaceMarker queues MEStreamSinkMarker with the caller's context value.
//
// Registration is COM-only (HKLM CLSID keys native + WOW6432Node): MF has
// no MFTRegister-style category for sinks; hosts activate by CLSID.
// ============================================================================

#include "Common.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <string>

// IMFActivate / sink attributes (defined in MfSink.cpp).
// STAR_MF_SINK_OUTPUT_URL:         MF_ATTRIBUTE_STRING, output path or
//                                  file:// URL.
// STAR_MF_SINK_CONTAINER:          MF_ATTRIBUTE_STRING, container key:
//                                  "mkv" "webm" "mp4" "mov" "avi" "ogg" "asf"
//                                  (also accepts "matroska").
// STAR_MF_SINK_OUTPUT_BYTE_STREAM: MF_ATTRIBUTE_IUNKNOWN holding an
//                                  IMFByteStream used as AVIO output.
extern const GUID STAR_MF_SINK_OUTPUT_URL;
extern const GUID STAR_MF_SINK_CONTAINER;
extern const GUID STAR_MF_SINK_OUTPUT_BYTE_STREAM;

// Create a sink (IMFMediaSink / IMFFinalizableMediaSink / IMFAttributes /
// IMFClockStateSink) or an IMFActivate by CLSID. Container CLSIDs create a
// sink preset to that container; CLSID_StarPlayerSinkActivate creates the
// generic activate. Returns S_FALSE (and *ppv=nullptr) when clsid is not
// one of ours, so the class factory can fall through.
HRESULT StarCreateSinkObject(REFCLSID clsid, REFIID riid, void** ppv);

// Register/unregister the sink CLSIDs (HKLM COM keys, native + WOW6432Node).
// Appends report lines (does not clear `report`). Needs elevation.
HRESULT StarRegisterMediaSinks(const wchar_t* dllPath, std::wstring& report);
HRESULT StarUnregisterMediaSinks(std::wstring& report);

// One-line-per-container list for StarHardwareMftReport() / --test-mf:
// key, CLSID, FFmpeg muxer availability in this build.
std::wstring StarMediaSinkReport();
