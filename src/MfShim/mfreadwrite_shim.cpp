// StarPlayer app-local mfreadwrite.dll replacement (subset). See
// README-MF-SHIM.md for the supported/unsupported list matching
// mfreadwrite.def.
//
// Build: mfreadwrite_shim.cpp + mfshim_common.cpp, FFmpeg + ole32/kernel32
// only. Source reader: compressed passthrough by default, decode to
// NV12/RGB32/PCM/Float on request. Sink writer: stream-copy or encode raw
// input into the container implied by the URL extension.
#include "mfshim_common.h"

using namespace shim;

extern "C" {

STDAPI MFCreateSourceReaderFromURL(const WCHAR* url, IMFAttributes* /*attributes*/,
                                   IMFSourceReader** reader) {
    if (!url || !reader) return E_POINTER;
    *reader = nullptr;
    std::shared_ptr<ShimDemux> demux;
    HRESULT hr = OpenDemuxFromUrl(url, demux);
    if (FAILED(hr)) return hr;
    return CSourceReader::CreateFromDemux(demux, reader);
}
STDAPI MFCreateSourceReaderFromByteStream(IMFByteStream* stream,
                                          IMFAttributes* /*attributes*/,
                                          IMFSourceReader** reader) {
    if (!stream || !reader) return E_POINTER;
    *reader = nullptr;
    std::shared_ptr<ShimDemux> demux;
    HRESULT hr = OpenDemuxFromByteStream(stream, nullptr, demux);
    if (FAILED(hr)) return hr;
    return CSourceReader::CreateFromDemux(demux, reader);
}
STDAPI MFCreateSourceReaderFromMediaSource(IMFMediaSource* source,
                                           IMFAttributes* /*attributes*/,
                                           IMFSourceReader** reader) {
    if (!source || !reader) return E_POINTER;
    *reader = nullptr;
    return CSourceReader::CreateFromMediaSource(source, reader);
}
STDAPI MFCreateSinkWriterFromURL(const WCHAR* url, IMFByteStream* bytestream,
                                 IMFAttributes* /*attributes*/,
                                 IMFSinkWriter** writer) {
    if (!writer || (!url && !bytestream)) return E_POINTER;
    *writer = new CSinkWriter(url, bytestream);
    return S_OK;
}
STDAPI MFCreateSinkWriterFromMediaSink(IMFMediaSink* /*sink*/,
                                       IMFAttributes* /*attributes*/,
                                       IMFSinkWriter** writer) {
    if (writer) *writer = nullptr;
    return E_NOTIMPL; // no media sinks in the shim (honest stub, see README)
}

} // extern "C"
