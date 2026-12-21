# StarPlayer app-local Media Foundation shim

Replacement subset of `mfplat.dll` / `mf.dll` / `mfreadwrite.dll` for
machines where Media Foundation is missing or stripped: Windows N editions
without the Media Feature Pack, some LTSC images, and WinPE. Playback and
transcode basics (source reader, sink writer, source resolver, MFT
enumeration) are implemented over FFmpeg, and `mf.dll` additionally
implements the media-session/topology pipeline with EVR/SAR renderers and
capture devices (below). DXVA hardware decode in the shim, protected
media and DRM/PlayReady are not implemented and are never claimed.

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
  (source reader / sink writer / resolver / MFT enumeration, and the
  media-session/topology pipeline with EVR/SAR renderers) run. It does
  not provide the Windows Media Player, codecs for other apps system-wide,
  or PlayReady/DRM.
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

### mf.dll (`mf.def`, 20 exports)

Implemented: `MFCreateSourceResolver` (`CreateObjectFromURL` /
`CreateObjectFromByteStream`, sync and async; returns an `IMFMediaSource`
demuxing with FFmpeg and delivering **compressed** samples, like
Microsoft's sources — insert a decoder MFT, e.g. StarPlayer's),
`MFCreatePresentationDescriptor`, `MFCreateStreamDescriptor`,
`MFCreateSampleCopierMFT` (pass-through transform), `MFShutdownObject`
(also shuts down media sinks/sources), and the pipeline below. There are
no `E_NOTIMPL` stub exports left in mf.dll.

Media session / topology / clock (`src/MfShim/mf_session.cpp`):
`MFCreateMediaSession`, `MFCreateSequencerSource`, `MFCreateTopology`,
`MFCreateTopologyNode`, `MFCreateTopoLoader`, `MFCreatePresentationClock`,
`MFCreateSystemTimeSource`, `MFGetService`, `MFGetTopoNodeCurrentType`.
The session implements `IMFMediaSession` (`SetTopology` / `Start` /
`Pause` / `Stop` / `Close` / `Shutdown` / `GetClock` / `GetFullTopology`
/ `ClearTopologies` / `GetSessionCapabilities`) as an
`IMFMediaEventGenerator` queueing `MESessionTopologySet`,
`MESessionTopologyStatus`, `MESessionStarted`, `MESessionPaused`,
`MESessionStopped`, `MESessionClosed`, `MESessionEnded` and
`MESessionRateChanged`, `MESessionScrubSampleComplete`,
`MESessionNotifyPresentationTime` and `MENewPresentation` (sequencer);
`IMFGetService` on the session returns rate control
(`MF_RATE_CONTROL_SERVICE`, `IMFRateControl`/`IMFRateSupport`: forward
0.25×–4×, scrubbing at rate 0, reverse −0.25×..−4× by seek-back frame
stepping — see below) and forwards renderer services to the sinks.
Topologies are source-stream node → transform node(s) → output node
chains, including tee nodes (below). `SetTopology` while playing
**queues** the topology for transition at the end of the current one
(stock MF semantics; `MFSESSION_SETTOPOLOGY_CLEAR_CURRENT` replaces
immediately) — this is what sequencer segment queueing uses. Partial
topologies are completed by the topo loader: a compressed source stream
feeding a renderer directly gets a decoder MFT inserted — StarPlayer's generic
decoder (`…C807`/`…C808`) from `StarPlayerShellExt.dll` beside the shim
when present and accepting the type, otherwise an internal FFmpeg
decoder MFT with the same negotiation (NV12/RGB32 video, PCM/Float
audio). User-supplied transform nodes (object or `IMFActivate`) are
activated and negotiated in order; output-node activates are activated
and the resolved sink is recorded on the full topology, so
`GetFullTopology` shows source/transform/output nodes as resolved. The
presentation clock is QPC-based with rate, pause/restart and
`IMFClockStateSink` notifications; seek is `Start` with a `VT_I8`
position (also while playing), resume is `Start` with `VT_EMPTY` after
`Pause`. Aggregate sources and protected topologies are not supported.

Tee nodes (`MF_TOPOLOGY_TEE_NODE`, one input → multiple outputs):
a tee fans one stream out to several branches, each branch being
transform node(s) → output node, e.g. decoder → tee → EVR + an archive
media sink. Partial-topology completion inserts **one shared decoder
before the tee** when any branch needs decoded samples (a renderer, or a
sink rejecting the compressed type), so every branch then receives
decoded samples — an archive branch encodes rather than stream-copies
in that case; if every branch accepts the compressed type, no decoder
is inserted and compressed samples fan out. Each branch receives its
own `IMFSample` wrapper sharing the refcounted media buffers (no data
copy). **Backpressure/drop policy:** delivery is synchronous in branch
order, so the slowest branch backpressures the session pump and thus
the source requests, and **no samples are dropped at the tee**; a
branch whose sink returns an error is isolated (the sample is counted
as dropped for that branch and the other branches still receive it),
while the EVR's own late-frame drop still applies inside the renderer.
Duplicate branches for the same source stream without a tee are
rejected (`MF_E_INVALIDREQUEST`) — use a tee. `MFGetTopoNodeCurrentType`
on a tee returns its input type. The shim exports no archive sink of
its own; a tee branch can feed any `IMFMediaSink` (e.g. a sink-writer-
backed sink, as `shim_test --tee-test` does for MKV).

Sequencer source (`MFCreateSequencerSource`): the object implements
`IMFSequencerSource` (`AppendTopology` / `UpdateTopology` /
`DeleteTopology` / `UpdateTopologyFlags` / `GetPresentationContext`),
`IMFMediaSource`, `IMFMediaSourceTopologyProvider`
(`GetMediaSourceTopology`) and `IMFMediaSourcePresentationProvider`.
Append one partial topology per segment (source nodes must carry
`MF_TOPONODE_SOURCE` / `_PRESENTATION_DESCRIPTOR` /
`_STREAM_DESCRIPTOR`, else `MF_E_ATTRIBUTENOTFOUND`), flag the last
segment `SequencerTopologyFlags_Last`, queue the first segment topology
on the session, then queue each next segment in response to
`MENewPresentation` (its event data is the next segment's presentation
descriptor; each segment keeps its own PD, also returned by
`GetPresentationContext`). Queued segments are resolved (prerolled)
while the current segment plays; at end-of-stream the session
transitions on the **continuous presentation clock** — no clock reset,
sample timestamps offset by the previous segments' durations, renderer
sinks reused when their activates are reused — queueing
`MESessionTopologyStatus` (ended/started-source),
`MESessionNotifyPresentationTime` and `MESessionStarted` per segment,
and `MESessionEnded` only after the last segment. Without the Last
flag the session waits at a segment end for the application to queue
more. Honest limits: gapless-*ish*, not sample-accurate — the next
segment's decoders start at the transition (no decoder preroll), a
segment whose duration is unknown offsets by elapsed clock time, and
seeking across segment boundaries is not supported (seek is within the
current segment).

Scrubbing / rate control: `SetRate(TRUE, 0)` enters scrub mode (clock
frozen); each `Start` with a `GUID_NULL` + `VT_I8` position then
presents exactly one video frame — the first frame at/after the target,
presented at the target time — and queues
`MESessionScrubSampleComplete`. Scrub frames go to renderer leaves
only (archive branches are not fed), audio is discarded while
scrubbing, and a decoded-frame cache (≤150 frames / 128 MiB) serves
scrub-back steps inside its window; outside it, a scrub step is a
keyframe seek plus forward decode discarding frames before the target.
Reverse rates (−0.25×..−4×) are **best-effort seek-back frame
stepping** through that cache/keyframe seeks, not true reverse decode:
the clock stays frozen and steps backward one frame per interval.
`SetRate` back to a positive rate resumes forward playback from the
scrub position. Thinning (`thin=TRUE`) at forward rates ≥1.5× presents
every ⌈rate⌉-th video frame at renderer leaves (archive branches still
receive every sample) and mutes audio at ≥2×; the decoder still decodes
every compressed sample. `IMFRateSupport` reports slowest forward 0
(thin) / 0.25×, fastest 4×, reverse −0.25×..−4×.

Renderers (`src/MfShim/mf_evr.cpp`): `MFCreateVideoRendererActivate`,
`MFCreateAudioRendererActivate`, `MFCreateVideoRenderer`,
`MFCreateAudioRenderer`. The EVR is an `IMFMediaSink` + stream sink with
`IMFVideoRenderer`, `IMFVideoDisplayControl` (native/ideal size, video
position, aspect-ratio mode, video window, repaint, current image,
border colour, rendering prefs, fullscreen), `IMFGetService`
(`MR_VIDEO_RENDER_SERVICE`) and `IMFClockStateSink`. It presents
NV12/RGB32 (also ARGB32/YV12/I420/IYUV/YUY2/UYVY via swscale) to the
HWND through a D3D11 swapchain (BGRA upload, letterbox viewport, resize
via `ResizeBuffers`, repaint of the last frame), falling back to GDI
`StretchDIBits` when D3D11 or `d3dcompiler_47.dll` is unavailable.
Frames are scheduled against the presentation clock; frames more than
max(2 durations, 100 ms) late with a newer frame queued are dropped and
counted. A null HWND (or `STARPLAYER_SHIM_NULL_VIDEO=1`) selects the
headless presenter — frames are scheduled and counted, nothing is drawn
(documented shim extension; stock MF requires a window). Custom
mixer/presenter objects (`IMFVideoRenderer::InitializeRenderer` with
non-null arguments) return `E_NOTIMPL`. The SAR is an `IMFMediaSink` +
stream sink with `IMFSimpleAudioVolume`, `IMFAudioStreamVolume`,
`IMFGetService` (`MR_POLICY_VOLUME_SERVICE` / `MR_STREAM_VOLUME_SERVICE`)
and `IMFClockStateSink`, rendering PCM/Float through WASAPI shared mode
with PCM autoconversion and software volume/mute; with no endpoint (or
`STARPLAYER_SHIM_NULL_AUDIO=1`) it renders to a null device paced by the
presentation clock. Both sinks implement the shim-private
`IStarShimRendererStats` (`{9B4E2A11-7C3F-4D88-A612-3E91F0B4C811}`,
presented/dropped counts, null-renderer flag) and
`IStarShimRendererStats2` (`…C812`, additionally the last presented
sample's presentation time) used by the `shim_test` session/tee/
sequencer/scrub tests. `mf.dll` therefore also links `d3d11`, `dxgi`, `user32`
and `gdi32` (system DLLs present even on Windows N/WinPE images with a
desktop; the headless/null modes need none of them at runtime beyond
load-time imports).

Capture (`src/MfShim/mf_capture.cpp`): `MFEnumDeviceSources`,
`MFCreateDeviceSource`. Enumeration lists video cameras (DirectShow
`CLSID_VideoInputDeviceCategory`, friendly name + symbolic link), one
"StarPlayer Screen Capture" video device (documented shim extension,
symbolic link `starplayer-screen:`), WASAPI audio capture endpoints and
render-endpoint loopback devices (symbolic link
`starplayer-loopback:<endpoint-id>`), honouring the
`MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE` video/audio filter; a category with
no OS devices is honestly empty (typical under Wine — only the screen
device is always listed). `MFCreateDeviceSource` (or an activate's
`ActivateObject`) returns a live `IMFMediaSource` producing raw NV12
video / PCM16 audio: screen via DXGI desktop duplication with GDI
`BitBlt` fallback, camera via FFmpeg's `dshow` input when
`avdevice-63.dll` is present beside the shim (loaded dynamically, no hard
dependency; without it the camera source signals end-of-stream), audio
via WASAPI capture/loopback converted to PCM16. Capture sources are
live (`MFMEDIASOURCE_IS_LIVE`), pausable, and not seekable.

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

Everything else, including: `MFCreatePMPMediaSession`, DXVA/D3D device
managers (`MFCreateDXGIDeviceManager`), aggregate sources
(`MFCreateAggregateSource`),
`MFCreateTranscodeProfile`/`MFCreateTranscodeSink`, ASF/WMV profile APIs,
protected-media/DRM APIs, work-queue APIs (`MFPutWorkItem` and friends),
`MFCreateTrackedSample`, `MFCreateMediaBufferWrapper`,
`MFCreateWICBitmapBuffer`, `MFTGetInfo`, sample-grabber sink activates.
If an app imports one of these it needs real Media Foundation.

## Building (parent CMake)

Each DLL links `mfshim_common.cpp` plus its own shim file; mfplat also
links the per-codec family table:

```cmake
add_library(mfplat SHARED MfShim/mfplat_shim.cpp MfShim/mfshim_common.cpp
                          MftPerCodec.cpp MfShim/mfplat.def)
target_compile_definitions(mfplat PRIVATE STAR_MFT_PERCODEC_NO_MFTREGISTER)
add_library(mf SHARED MfShim/mf_shim.cpp MfShim/mf_session.cpp
                      MfShim/mf_evr.cpp MfShim/mf_capture.cpp
                      MfShim/mfshim_common.cpp MftPerCodec.cpp MfShim/mf.def)
add_library(mfreadwrite SHARED MfShim/mfreadwrite_shim.cpp
                               MfShim/mfshim_common.cpp MfShim/mfreadwrite.def)
# link each against: avformat avcodec avutil swscale swresample ole32
# oleaut32 advapi32 shlwapi ws2_32 (mfplat needs advapi32 for the
# disabled-family registry config); mf additionally links d3d11 dxgi
# user32 gdi32 for the EVR presenter and screen capture. mf_session.cpp /
# mf_evr.cpp / mf_capture.cpp are mf.dll-only: do not add them to mfplat
# or mfreadwrite, and never INITGUID evr.h/mmdeviceapi.h in them (their
# GUIDs are defined by value to avoid duplicating mfshim_common.cpp's).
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
the shim import libraries (plus the shim-private renderer-stats IID):

```
shim_test <media-file-or-url> [max-samples] [--decode] [--sink-test]
shim_test <media-file-or-url> --session-test
shim_test <media-file-or-url> --capture-test
shim_test <media-file-or-url> --tee-test
shim_test <media-file-or-url> --sequencer-test
shim_test <media-file-or-url> --scrub-test
```

Exit code 0 when at least one sample was read. `--session-test` builds a
partial topology (file source → EVR headless + SAR) through
`MFCreateMediaSession`, requires `MESessionTopologySet`/`Started`/`Ended`
and presented frames > 0, then prints capture enumeration;
`--capture-test` prints `MFEnumDeviceSources` enumeration only.
`--tee-test` builds file → tee → EVR headless + an MKV archive sink
(sink-writer-backed, in the test), counts presented vs sink samples and
re-opens the MKV; `--sequencer-test` plays the file twice back-to-back
through `MFCreateSequencerSource` with `MENewPresentation` queueing and
requires per-segment `MESessionStarted`/topology-status events and
presented counts ≈ 2× one clip; `--scrub-test` checks rate support,
scrub seek to the midpoint plus forward/back frame steps (timestamp
jumps via `IStarShimRendererStats2`), reverse stepping, resume, seek
while playing and thinned 4× playback to the end.
