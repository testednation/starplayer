# StarPlayer app-local Media Foundation shim

Replacement subset of `mfplat.dll` / `mf.dll` / `mfreadwrite.dll` for
machines where Media Foundation is missing or stripped: Windows N editions
without the Media Feature Pack, some LTSC images, and WinPE. Playback and
transcode basics (source reader, sink writer, source resolver, MFT
enumeration) are implemented over FFmpeg; the media-session/topology
pipeline, DXVA/D3D, capture and DRM are not.

## Install (app-local only)

Copy beside the application executable — **never into System32**:

```
YourApp.exe
mfplat.dll        (this shim)
mf.dll            (this shim)
mfreadwrite.dll   (this shim)
StarPlayerShellExt.dll   (for MFTEnumEx activation of Star MFTs)
avformat-*.dll  avcodec-*.dll  avutil-*.dll  swscale-*.dll  swresample-*.dll
libwinpthread-1.dll      (only if built with mingw without static winpthread)
```

The Windows loader binds the app's `mfplat`/`mf`/`mfreadwrite` imports to
the copies beside the exe before System32, so no registration, admin
rights, or system change is needed, and removing the files restores stock
behaviour. On a machine that already has Media Foundation this also works,
but stock MF is more complete — prefer the shim only where MF is absent.
Note some Windows components use KnownDLLs / SxS redirection for system
DLLs; `mfplat.dll` is not a KnownDLL, so app-local placement works for
ordinary applications, but protected/system processes will not (and should
not) load it.

FFmpeg DLLs are required at runtime (the shim links avformat, avcodec,
avutil, swscale, swresample normally, not delay-loaded). Use the same
FFmpeg build StarPlayer ships; codec coverage follows that build.

### Windows N / LTSC / WinPE notes

- **Windows N without Media Feature Pack:** `mfplat.dll` etc. are absent;
  apps importing them fail to start. The shim lets MF-based playback code
  (source reader / sink writer / resolver / MFT enumeration) run. It does
  not provide the Windows Media Player, codecs for other apps system-wide,
  PlayReady, or the MF media session.
- **LTSC:** MF is usually present but some codecs (HEVC, AV1, …) are not.
  Prefer StarPlayer's registered MFTs there; use the shim only for apps
  that must be self-contained.
- **WinPE:** copy the shim + FFmpeg DLLs beside the app in the image.
  Nothing is registered and no service is needed. `MFCreateTempFile` needs
  a writable temp directory (`GetTempPathW`); set `TEMP`/`TMP` in the PE
  environment if your image has none.

## Supported API (exactly the .def exports)

### mfplat.dll (`mfplat.def`, 30 exports)

Implemented: `MFStartup`, `MFShutdown`, `MFLockPlatform`, `MFUnlockPlatform`,
`MFCreateAttributes`, `MFCreateMediaType`, `MFCreateSample`,
`MFCreateMemoryBuffer`, `MFCreateAlignedMemoryBuffer`,
`MFCreateMediaBufferFromMediaType`, `MFCreate2DMediaBuffer` (contiguous
buffer + `IMF2DBuffer`), `MFCreateMediaEventQueue`, `MFCreateAsyncResult`,
`MFInvokeCallback`, `MFCreateMFByteStreamOnStream`,
`MFCreateMFByteStreamOnStreamEx`, `MFCreateMFByteStreamWrapper` (returns
the stream as-is), `MFCreateFile`, `MFCreateTempFile` (delete-on-close),
`MFGetStrideForBitmapInfoHeader`, `MFCalculateImageSize`,
`MFTRegister`/`MFTUnregister` (**in-process only** — recorded in the local
registry like `MFTRegisterLocal`, never written to the system registry),
`MFTRegisterLocal`, `MFTRegisterLocalByCLSID`, `MFTUnregisterLocal`,
`MFTUnregisterLocalByCLSID`, `MFTEnumEx`, `MFGetMFTMerit` (returns merit 0,
unverified — no signature check is performed).

`MFTEnumEx` enumerates, for decoder categories, the StarPlayer per-codec
families (`src/MftPerCodec.h`, CLSIDs `…C830`–`…C84A`, skipping families
disabled in `HKCU\Software\StarPlayer\DisabledMftCodecs` or missing from
the FFmpeg build) plus the generic Star decoders (`…C807`/`…C808`); for
encoder/processor categories the generic Star encoders/processor
(`…C80C`/`…C80D`/`…C80E`); plus anything registered locally in-process.
`IMFActivate::ActivateObject` loads `StarPlayerShellExt.dll` beside the
shim DLL (then beside the exe, then the search path) and creates the CLSID
via its `DllGetClassObject`, falling back to normal COM activation.

Honest stub: `MFCreateDXGISurfaceBuffer` → `E_NOTIMPL` (no D3D/DXVA).

### mf.dll (`mf.def`, 9 exports)

Implemented: `MFCreateSourceResolver` (`CreateObjectFromURL` /
`CreateObjectFromByteStream`, sync and async; returns an `IMFMediaSource`
demuxing with FFmpeg and delivering **compressed** samples, like
Microsoft's sources — insert a decoder MFT, e.g. StarPlayer's),
`MFCreatePresentationDescriptor`, `MFCreateStreamDescriptor`,
`MFCreateSampleCopierMFT` (pass-through transform), `MFShutdownObject`.

Honest stubs (exported so importers load and can fall back, all
`E_NOTIMPL`): `MFCreateMediaSession`, `MFCreateTopology`,
`MFCreateTopologyNode`, `MFCreateTopoLoader`. There is no media-session
pipeline in the shim.

### mfreadwrite.dll (`mfreadwrite.def`, 5 exports)

Implemented: `MFCreateSourceReaderFromURL`,
`MFCreateSourceReaderFromByteStream`, `MFCreateSourceReaderFromMediaSource`
(shim sources are adopted directly; foreign `IMFMediaSource`s are read via
the public event protocol), `MFCreateSinkWriterFromURL`.

Source reader: stream selection, native/current media types,
`SetCurrentMediaType` to the native subtype (compressed passthrough) or to
NV12/RGB32 video / PCM/Float audio (FFmpeg decode + swscale/swresample,
optional resize / resample / channel conversion via the requested type);
other conversions → `MF_E_INVALIDMEDIATYPE`. `ReadSample` (any-stream,
first-audio/video, or specific stream; `MF_SOURCE_READERF_ENDOFSTREAM` at
EOF after decoder flush), `SetCurrentPosition` (100 ns format only),
`Flush`, `GetPresentationAttribute` (`MF_PD_DURATION` only).
`GetServiceForStream` → `E_NOTIMPL`. Default stream selection is **all
streams selected**. Subtitle/data streams are not exposed. Compressed
sample times are PTS in decode order (B-frames reorder, as with stock MF);
audio may start slightly negative (codec priming).

Sink writer: `AddStream` (target type) + `SetInputMediaType` either
stream-copies compressed samples of the same subtype (H.264/AAC/… into
MP4/MKV/MOV/… by URL extension; DTS is synthesized monotonically from PTS)
or encodes raw NV12/RGB32/PCM/Float input with FFmpeg encoders (H.264 via
libx264, HEVC via libx265, AAC/FLAC/MP3/Opus/Vorbis/AC-3/PCM/… depending
on the FFmpeg build; missing encoder → `MF_E_INVALIDMEDIATYPE` at
`BeginWriting`). Compressed→different-compressed transcode is not
supported. `BeginWriting`/`WriteSample`/`Finalize`/`Flush` (flush ends
encoder input — call before `Finalize`)/`GetStatistics` work;
`SendStreamTick`/`PlaceMarker`/`NotifyEndOfSegment` are accepted no-ops;
`GetServiceForStream` → `E_NOTIMPL`. Output to an `IMFByteStream` is
supported (custom AVIO).

Container choice mirrors the Star media sinks (`src/MfSink.cpp`, v2.9.0):
`.mkv`→Matroska, `.webm`→WebM, `.mp4`/`.m4v`/`.m4a`→MP4, `.mov`→MOV,
`.avi`→AVI, `.ogg`/`.oga`/`.ogv`/`.opus`→Ogg, `.asf`/`.wmv`/`.wma`→ASF
(explicit extension table first, then FFmpeg's guess, defaulting to MP4).
`MfSink.cpp` itself is **not** linked into the shim — it calls real mfplat
APIs (`MFCreateAttributes`, `MFCreateDXGISurfaceBuffer`, …) that the shim
replaces — so `mfshim_common.cpp` mirrors its choices instead: a raw
target type (NV12/RGB32/PCM/Float) into one of those containers is encoded
with the container codec (WebM→VP9/VP8 + Opus/Vorbis, Ogg→Theora +
Opus/Vorbis, ASF→WMV3/MPEG-4 + WMA/AAC, MKV/MP4/MOV/AVI→H.264/MPEG-4 +
AAC/MP3/FLAC; `*_mf` encoders never used) rather than muxing raw frames,
and WebM stream-copy of a non-WebM codec fails with
`MF_E_INVALIDMEDIATYPE` at `BeginWriting`. `shim_test --sink-test`
exercises MKV stream-copy + NV12 encode and WebM encode (explicit and
raw target) and re-opens the results.

Honest stub: `MFCreateSinkWriterFromMediaSink` → `E_NOTIMPL` (the shim
has no `IMFMediaSink` implementation; the Star media sinks in
`StarPlayerShellExt.dll` are for real-MF machines).

### Not exported (importing apps will fail to load — by design)

Everything else, including: media session/topology beyond the stubs above,
`MFCreatePMPMediaSession`, DXVA/D3D device managers
(`MFCreateDXGIDeviceManager`), `MFCreateVideoRenderer` and all EVR/SAR
renderers, capture (`MFCreateDeviceSource`, `MFEnumDeviceSources`),
`MFCreateTranscodeProfile`/`MFCreateTranscodeSink`, ASF/WMV profile APIs,
protected-media/DRM APIs, work-queue APIs (`MFPutWorkItem` and friends),
`MFCreateTrackedSample`, `MFCreateMediaBufferWrapper`,
`MFCreateWICBitmapBuffer`, `MFTGetInfo`. If an app imports one of these it
needs real Media Foundation.

## Building (parent CMake)

Each DLL links `mfshim_common.cpp` plus its own shim file; mfplat also
links the per-codec family table:

```cmake
add_library(mfplat SHARED MfShim/mfplat_shim.cpp MfShim/mfshim_common.cpp
                          MftPerCodec.cpp MfShim/mfplat.def)
target_compile_definitions(mfplat PRIVATE STAR_MFT_PERCODEC_NO_MFTREGISTER)
add_library(mf SHARED MfShim/mf_shim.cpp MfShim/mfshim_common.cpp MfShim/mf.def)
add_library(mfreadwrite SHARED MfShim/mfreadwrite_shim.cpp
                               MfShim/mfshim_common.cpp MfShim/mfreadwrite.def)
# link each against: avformat avcodec avutil swscale swresample ole32
# (mfplat also advapi32 for the disabled-family registry config)
```

Rules that keep the shim self-contained:

- **Never link** `mfplat`, `mf`, `mfreadwrite`, or `mfuuid` import
  libraries into the shim DLLs. All MF GUID constants are defined in
  `mfshim_common.cpp` via `INITGUID`; under mingw `GUID_NULL` and
  `IID_IUnknown` are also defined there, so do not link `uuid.lib` into
  the shim DLLs either (MSVC gets `IID_IUnknown` from INITGUID/uuid.lib —
  the local definition is mingw-guarded).
- `STAR_MFT_PERCODEC_NO_MFTREGISTER` is required for the mfplat build:
  without it `MftPerCodec.cpp` calls the real `MFTRegister`, i.e. mfplat
  would import from itself.
- Build all three DLLs from the same source with the same compiler/ABI
  flags: mfreadwrite adopts a media source created by mf.dll through a
  private interface passing a shared demux object whose layout is fixed by
  `mfshim_common.h`. COM objects otherwise cross DLL boundaries by IID
  only, as normal.
- With mingw, link the C++ runtime and winpthread statically
  (`-static-libgcc -static-libstdc++`, static winpthread) or ship
  `libwinpthread-1.dll` beside the app.
- x86 builds work the same way (the code is pointer-size clean); keep the
  shim, ShellExt, FFmpeg and app architectures matching.

`shim_test.cpp` is a console smoke test using only public MF headers and
the shim import libraries:

```
shim_test <media-file-or-url> [max-samples] [--decode]
```

Exit code 0 when at least one sample was read.
