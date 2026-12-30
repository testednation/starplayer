# StarPlayer

<p align="center">
  <strong>High-Performance Direct3D 11 Media Player & Windows Shell Extension</strong><br>
  <em>Powered by FFmpeg, Direct3D 11, WASAPI, Sony Mobile BRAVIA Engine, and 10 Iconic Themes</em>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Version-v3.5.0-blue.svg" alt="Version">
  <img src="https://img.shields.io/badge/Build-20261230-green.svg" alt="Build">
  <img src="https://img.shields.io/badge/Platform-Windows%20XP%20%7C%2010%20%7C%2011%20(x64%20%2F%20x86)-purple.svg" alt="Platform">
  <img src="https://img.shields.io/badge/Codecs-Universal%20MFT%20%2B%20WIC%20%2B%20VLC%20%2B%20PowerDVD%20%2B%20SVP-orange.svg" alt="Codecs">
  <img src="https://img.shields.io/badge/License-MIT-lightgrey.svg" alt="License">
</p>

<p align="center">
  <img src="screenshots/video-peek-zoom-v3.5.0.png" alt="StarPlayer v3.5.0 Video Peek 4x Timeline Zoom &amp; Live Decoder Stats HUD" width="88%">
</p>

<p align="center">
  <img src="screenshots/video-merger-split-v3.5.0.png" alt="StarPlayer v3.5.0 Lossless Video Merger &amp; Splitter" width="48%">
  &nbsp;
  <img src="screenshots/video-peek-hover-v3.4.0.png" alt="StarPlayer Async HD 224x126 Hover Video Peek Card" width="48%">
</p>

<p align="center">
  <img src="screenshots/video-peek-v3.4.0.png" alt="StarPlayer Video Peek Filmstrip" width="48%">
  &nbsp;
  <img src="screenshots/starplayer-welcome-v3.4.0.png" alt="StarPlayer Welcome Hub &amp; StarFont Typography" width="48%">
</p>

> **What's New in v3.5.0 (Build 20261230) — LosslessCut Multi-Segment Split & Invert-Cut (Ad Removal), Video Peek Zoom Controls & Live Decoder Diagnostics:**
> - **LosslessCut-Style Multi-Segment Split, Keep & Invert-Cut (`Ctrl+Shift+X`, `Ctrl+Alt+X`, `--cut-out=`, `--split-dir=`)**:
>   - **In-Player Instant A–B Lossless Actions**: Set `[` and `]` on any video and press **`Ctrl+Shift+X`** (*Export A–B Segment Losslessly*) or **`Ctrl+Alt+X`** (*Remove A–B Section / Invert-Cut* — seamlessly removes the selected ad/dead-air span and joins `[0, A]` + `[B, End]` with chapter markers & MP4 `+faststart`), also available in the Tools right-click menu.
>   - **Lossless Video Merger & Splitter GUI (`Ctrl+Shift+M`)**: Added **`Split / Dup`** (slice/duplicate a clip into trimmed segments with one click), **`Export Separate`** (export every queued/trimmed segment into its own standalone lossless file), and single-clip lossless trim export on `Merge Videos Losslessly`.
>   - **Headless CLI**: `--cut-out=out.mp4 --keep=1:4 --keep=10:14 input.mp4`, `--cut-out=trimmed.mp4 --remove=4:10 input.mp4`, and `--split-dir=out --seg=0:4 --seg=6:10` (or `--split-every=5`) — verified under Wine x64 and native Windows x64 + Win32 x86 CI runners with `ffprobe` + `ffmpeg -v error -f null -`.
> - **Interactive Video Peek Timeline Zoom Controls & Wheel Zoom**:
>   - Clickable **`−`**, **`1x`–`16x`**, and **`+`** pills right inside the Video Peek Filmstrip header bar (`ACTION_PEEK_ZOOM_OUT`, `ACTION_PEEK_ZOOM_RESET`, `ACTION_PEEK_ZOOM_IN`), plus mouse wheel timeline zooming directly over the Video Peek Strip or Seekbar with automatic timecode width expansion (`00:14 / 00:24 [4x]`).
> - **Honest Active Decoder Diagnostics & Expanded Verification**:
>   - `CPlayerEngine::GetHWAccelName()` tracks runtime `m_hwFallbackToSw` and live `m_hwDeviceCtx`/`m_hwPixFmt`, updating the `Tab` Stats HUD live when software fallback activates.
>   - Full **`StarMfShimTest.exe`** suite (decode, sink, session, tee `150/150`, sequencer `300/434`, scrub/reverse/thin-4x, capture) and native Windows x64 + Win32 x86 smoke tests verified at `-O2`.
> - **Smoke-test checklist** updated: `docs/SMOKE-TEST-v3.5.0.md`.
>
> **Previously in v3.4.0 (Build 20261229) — Mouse & Keyboard Slider Fixes, Async HD Video Peek + Filmstrip & Professional Typography (`StarFont`):**
> - **Mouse & Keyboard Slider / Seeking Bug Fixes**:
>   - **Keyframe Snap-Back Trap Fixed**: `CPlayerEngine::DecodeLoop` now honors `AVFormatContext::start_time`, clears `pb->eof_reached`/`error`, advances frame-accurately from the preceding keyframe up to the exact requested timestamp (up to 600 packets / 240 frames, aborting early on newer seeks), renders the landed frame immediately even while paused, and never overwrites `m_currentPositionSec` backwards to `00:00` — fixing both mouse seekbar drags and `Left`/`Right` arrow keys on 5–10s GOP videos.
>   - **Reliable Mouse Seekbar & Volume Dragging**: Expanded `OnMouseDown` hitboxes (`±8px` H / `±12px` V seekbar, `±6px` H / `±10px` V volume slider), prevented `OnMouseLeave` from canceling active drags, finalized ratios in `OnMouseUp(x, y)`, added `::SetFocus(hwnd)` + selective `SetCapture(hwnd)` in `WM_LBUTTONDOWN`, and guarded transport-bar padding clicks/double-clicks from accidentally toggling Play or Fullscreen.
>   - **Responsive Keyboard Navigation & Loop-Zoom Fix**: `Left`/`Right` (`±5s`, `Shift` `±1s`, `Ctrl` `±30s`, `Ctrl+Shift` `±60s`), `Home`/`End`, `0`–`9` (0%–90% jump), and `Up`/`Down` volume arrows now sync the slider thumb & OSD immediately; fixed Loop-Zoom passing seconds instead of ratio; added automatic software video decoder fallback when D3D11VA/DXVA2 fails on the first packet.
>   - **Playlist Switch Use-After-Free Fix**: Fixed a Use-After-Free bug in `CStarPlayerApp::OpenFile` where `BuildPlaylistFromFolder()` cleared `m_playlist` while `const std::wstring& path` referenced `m_playlist[index]`, causing `NextTrack`/`PrevTrack` and EOF auto-advance to show `"Failed to open media"`.
> - **Enhanced Video Peek (Async HD Hover/Scrub Card + Interactive Filmstrip)**:
>   - **Zero-Freeze Background Video Peek Worker & 96-Frame LRU Cache**: Replaced synchronous `WM_PAINT` thumbnail extraction with a thread-safe asynchronous worker (`GetPeekThumbnailAsync` & `GetPeekFilmstripAsync`), eliminating UI stalls while hovering or dragging across the timeline.
>   - **HD `224×126` Hover & Scrub Video Peek Card**: Appears on both seekbar hover and active drag, featuring a downward pointer caret, mini cyan progress indicator, tabular monospace `MM:SS • XX%` readout, and chapter/bookmark badge.
>   - **Interactive Video Peek Filmstrip (`F4`, `PEEK` pill, View menu, `--peek`)**: Floating glass timeline drawer displaying 4–8 frame-accurate extracted scenes with timestamps; click any tile to jump immediately.
> - **Professional Typography System (`StarFont`)**:
>   - Runtime font probe (`src/FontSystem.h`, `src/FontSystem.cpp`) selecting `Segoe UI Variable Text/Display` → `Inter` → `Segoe UI` → `SF Pro` → `IBM Plex Sans` → `Liberation Sans`, paired with tabular monospace (`Cascadia Mono` → `JetBrains Mono` → `Consolas` → `IBM Plex Mono` → `Liberation Mono`) for timecodes, Stats HUD, and shortcut badges with `OUT_TT_PRECIS` + `CLEARTYPE_QUALITY`.
>   - Wired across the transport bar, Welcome Hub, Video Peek, OSD, Stats HUD, docked Appbar, PotPlayer menus, Video Merger, Codec Manager, Rename dialog, lyrics, and subtitles.
> - **Smoke-test checklist** updated: `docs/SMOKE-TEST-v3.4.0.md`.
>
> **Previously in v3.3.0 (Build 20261228) — LosslessCut-Style Video Merger & Modern Dark UI Polish:**
> - **Lossless Video Merger & Concatenator (`Ctrl+Shift+M`, Tools menu, `MERGE` toolbar button, `--merge` / `--merge-out=`)**: Native `libavformat` zero-reencode stream-copy video joining inspired by LosslessCut — joins MP4, MKV, MOV, MPEG-TS, and WebM files at disk speed without re-encoding.
>   - **Proportional Segment Timeline & Compatibility Audit**: Interactive color-coded timeline preview bar (clickable to select segments), per-clip stream probing (video codec/resolution/FPS, audio codec/sample rate/channels, subtitle count, duration, file size), and real-time compatibility banner (green match vs. amber mismatch calling out exact differing clips).
>   - **Full Clip Workflow**: Drag-and-drop reordering, Move Up/Down, natural numeric sort (`clip2` before `clip10`), Reverse, From Playlist import, per-clip lossless trim modal (`In`/`Out` seconds or `MM:SS.cc`, keyframe-aligned), automatic `AVChapter` chapter markers from each merged file, `movflags=+faststart` for MP4/MOV, all-stream & metadata preservation, progress & cancel, and optional auto-open in StarPlayer.
>   - **Headless CLI**: `StarPlayer.exe --merge-out=joined.mp4 [--no-chapters] [--primary-streams] [--no-faststart] [--trim=<1-idx>:<in>:<out>] clip1.mp4 clip2.mp4 ...` (verified under Wine + `ffprobe` + full `ffmpeg -v error -f null -` decode across MP4, MKV, per-clip trim, and mismatch audit).
> - **Modern Dark UI Polish (`DarkThemeUI`)**: Unified Midnight Onyx & Electric Cyan design system with runtime `dwmapi.dll` dark title bars (zero static import for XP/Wine compatibility), owner-drawn hover/press rounded buttons, gradient headers, and elevated dark cards across **Video Merger**, **Codec Manager**, **Batch Transcoder**, **Quick Control Box**, **Open URL / Stream**, and **PotPlayer Menu**.
> - **Main Player Welcome Hub & Transport Bar Overhaul**: Redesigned Welcome Hub with vector StarPlayer emblem and 4 clickable quick-action cards (`Open Media`, `Merge Videos`, `Open Stream`, `Codec Manager`); refined Modern Dark transport bar with `Prev`/`Next`, featured `MERGE` & `LIST` pills, rounded pill seekbar & volume slider, LosslessCut A-B trim highlight band, crisp 2 px audio waveform bars, fixed slide-out Playlist Drawer layout (with one-click `MERGE`), and multi-file drag-and-drop queue support.
> - **Optimization UB Fix (`min`/`max` dangling reference)**: Fixed a pre-existing C++ undefined behavior bug in local `min`/`max` templates (`decltype(a < b ? a : b)` deduced a dangling lvalue reference when `T == U`) in `UIOverlay.cpp`, `StarPlayerApp.cpp`, `PreviewHandler.cpp`, and `ThumbnailProvider.cpp`, preventing seekbar/timecode corruption under `-O2`/`-O3`.
> - **Smoke-test checklist** updated: `docs/SMOKE-TEST-v3.3.0.md`.
>
> **Previously in v3.2.0 (Build 20261222) — JBIG2 Huffman/MMR/EXTTEMPLATE, WOFF/WOFF2/CFF2/Color Fonts, -O2 UB Fix:**
> - **JBIG2 completed**: Huffman-coded symbol dictionaries and text regions (standard tables B.1-B.15 + custom Huffman table segments, run-coded symbol IDs, Huffman refinement/aggregation), MMR-coded generic/pattern/halftone data, and EXTTEMPLATE (12-AT template 0) generic regions, on top of the v3.1.0 arithmetic paths. 10 fixtures (9 pixel-validated against Poppler, EXTTEMPLATE hand-verified); codec test 35 pass / 0 fail / 1 skip under Wine.
> - **Web + color fonts in SVG/PDF/EPS text**: WOFF (own inflate) and WOFF2 (transformed glyf/loca/hmtx; Brotli via the bundled `brotlidec.dll` beside the exe, built from google/brotli v1.1.0, MIT — see `deps/brotli/README.md`), CFF2 variable fonts at the default instance, COLR v0 + CPAL layered color glyphs, and sbix/CBDT embedded-PNG bitmap glyphs, all wired into the SVG/PDF/EPS rasterizer. Without `brotlidec.dll`, WOFF2 fonts fail to load cleanly and everything else is unaffected.
> - **Root-cause fix for the -O2/-O3 crash (releases no longer pinned to -O1)**: COM interfaces implemented outside their translation unit (`IStarShimRendererStats`/`2`, `IMFSequencerSource`, `IMFMediaSourceTopologyProvider` in `shim_test.cpp`; `ICreateDevEnumShim` in `mf_capture.cpp`; `IStarSequencerInternal` in `mf_session.cpp`) were declared in anonymous namespaces. With internal linkage GCC may assume every derivation is visible in the TU; the only visible derivations leave the methods pure, so -O2/-O3 devirtualization replaced vtable calls with a direct call to `__cxa_pure_virtual` — a weak undefined symbol, i.e. a jump to address 0. The interfaces now have external linkage, the shim DLLs/test force-link the real `__cxa_pure_virtual` as hardening, and the whole app ships at **-O2** (shim session/tee/sequencer/scrub/sink tests pass 3/3 at -O2 and -O3 under Wine x64; -O3 whole-app is not shipped).
> - **Smoke-test checklist** updated: `docs/SMOKE-TEST-v3.2.0.md` in repo, installers and portable (replaces the v3.1.0 checklist).
> - **Honest gaps**: JBIG2 Huffman refinement with `BMSIZE=0` not handled/verified, random-access standalone JBIG2 files unsupported; CFF2 renders the default instance only (no variation coordinates), COLR v1 paint graphs and SVG-in-OpenType unsupported, sbix/CBDT only embedded-PNG strikes; sequencer/reverse/JXL gaps from v3.1.0 unchanged; real-Windows D3D11/WASAPI/capture, Movies & TV/Photos/Paint/Explorer and x86 runtime still unverified (Wine/headless only); XP installer version-bumped + brotlidec bundled, not rebuilt/tested on XP.
>
> **Previously in v3.1.0 (Build 20261221) — Tee Nodes + Sequencer + Scrubbing, JXL Animation, JBIG2 PDF:**
> - **Tee nodes in the MF shim**: `MF_TOPOLOGY_TEE_NODE` fans one stream to multiple branches (e.g. decoder -> EVR presenter + MKV archive sink) with one shared decoder inserted before the tee when a branch needs raw frames; each branch gets its own sample wrapper over shared refcounted buffers. Synchronous fan-out: slowest branch backpressures, no tee drops, a failing branch is isolated. Verified headless: 150 video presented + 150 archived, MKV re-opened with 150 samples.
> - **Sequencer source**: `MFCreateSequencerSource` / `IMFSequencerSource` (Append/Update/Delete topology, presentation context), queued `SetTopology` while playing, per-segment presentation descriptors, `MENewPresentation` + per-segment topology-status/started events, continuous-clock transitions. Verified: two clips back-to-back, 300 video + 434 audio presented (exactly 2x one clip).
> - **Scrubbing + rate**: seek via `Start(GUID_NULL, VT_I8)`, rate-0 scrub mode presenting exactly one frame (`MESessionScrubSampleComplete`) with a decoded-frame cache for scrub-back, thinning at >=1.5x (archive branches unthinned, audio muted >=2x), reverse -0.25..-4x as seek-back frame stepping (not true reverse decode), full `IMFRateSupport`.
> - **JPEG XL animation in WIC**: multi-frame JXL encode (per-frame delays, loop count) and animated JXL decode with per-frame delay/loop metadata, via FFmpeg `libjxl_anim`. Round-trip verified (3 frames, delays preserved except the last frame repeats the previous delay — an FFmpeg/libjxl_anim limitation, documented).
> - **JBIG2 PDF images**: native arithmetic-coded JBIG2 decoder (generic/symbol-dictionary/text/pattern/halftone/refinement regions, `JBIG2Globals`) — scanned/OCR PDFs now render instead of skipping images; fixtures pixel-validated against Poppler. Huffman/MMR-coded JBIG2 still skipped with a warning (fixed in v3.2.0).
> - **Smoke-test checklist** updated: `docs/SMOKE-TEST-v3.2.0.md` in repo, installers and portable.
> - **Honest gaps**: sequencer transitions are gapless-ish (next segment's decoders start at transition, no decoder preroll; no cross-segment seek); reverse is frame stepping with a frozen clock; JXL loop count only via `jxll` container box, tiny animations may decode without delays; JBIG2 Huffman/MMR/EXTTEMPLATE unsupported (fixed in v3.2.0); real-Windows D3D11/WASAPI/capture, Movies & TV/Photos/Paint/Explorer and x86 runtime still unverified (Wine/headless only); XP installer version-bumped only.
>
> **Previously in v3.0.0 (Build 20261220) — MF Session/Topology + EVR Presenter + Capture in Shim, Codec Manager GUI:**
> - **Media session + topology in the app-local MF shim** (`mf.dll` 9 -> 19 exports): `MFCreateMediaSession` (SetTopology/Start/Pause/Stop/Close/Shutdown, topology/started/paused/stopped/ended events), `MFCreateTopology`/nodes, partial-topology completion (file source -> EVR + audio renderer inserts Star/FFmpeg decoder MFTs), presentation clock + rate control (0.25-4x forward), `MFCreateVideoRendererActivate`/`MFCreateAudioRendererActivate`, `MFGetService`. For Windows N/LTSC/Server/WinPE apps that drive MF sessions — copy `mf-shim/` beside the app, never System32. No DRM/protected path.
> - **EVR presenter + audio renderer**: D3D11 swapchain present to HWND (letterbox, resize repaint, GDI fallback), clock scheduler with late-frame drop, `IMFVideoDisplayControl`; WASAPI shared PCM renderer with volume/mute and clock-paced null device. Headless/null modes for testing.
> - **Capture sources**: `MFEnumDeviceSources`/`MFCreateDeviceSource` — DirectShow cameras (FFmpeg dshow), screen capture (DXGI duplication, GDI fallback), WASAPI microphone/loopback, as live `IMFMediaSource`s.
> - **Codec Manager GUI rebuilt**: 27 per-family MFT checkboxes with search/filter, hardware MFT toggle, Stock / Star Preferred / Star Only radio with backup/restore, WIC decoder/encoder and MF handler toggles, media-sink status, shim install status, live Test video/audio + Test pictures buttons with results pane, plain-language labels, Segoe UI. Same HKCU config as CLI (`--mft-disable=`, `--hw-mft=`, `--replace-mode=`).
> - **Smoke-test checklist**: `docs/SMOKE-TEST-v3.2.0.md` (~10 min real-Windows checks) in repo, installers and portable; Codec Manager screenshot in `docs/screenshots/`.
> - **Honest gaps**: real-Windows D3D11 present, WASAPI render/capture, DXGI duplication and DirectShow cameras are code-complete but only headless/null paths exercised under Wine (session test: TopologySet/Started/Ended, 105 video + 217 audio frames presented headless, capture enumeration 1 screen source / 0 audio under Wine); tee nodes, sequencer sources, scrubbing, custom EVR mixer/presenter and DRM unsupported; byte-stream/scheme handler ticks apply together; real-Windows Movies & TV/Photos/Paint/Explorer and x86 runtime unverified; XP installer version-bumped only.
>
> **Previously in v2.9.0 (Build 20261220) — Hardware MFTs + Media Sinks, Real Fonts + Encrypted PDF + SVG Filters:**
> - **Async hardware decoder MFTs** (H.264/HEVC/AV1/VP9): true async `IMFTransform` + `IMFMediaEventGenerator` (`METransformNeedInput`/`HaveOutput`, async-unlock enforced), `MF_SA_D3D11_AWARE`, `MFT_MESSAGE_SET_D3D_MANAGER` (D3D11 + D3D9 managers), FFmpeg D3D11VA/DXVA2 hwaccel with DXGI-surface output when the host device decodes, CPU NV12 fallback otherwise. Registered `ASYNCMFT|HARDWARE`, toggle with `--hw-mft=on|off`.
> - **Async hardware encoder MFT**: NVENC/QSV/AMF probed at runtime (only encoders the FFmpeg build actually has; `*_mf` refused to avoid MF recursion), low-latency options, D3D11-surface input accepted.
> - **Media sinks / muxers**: `IMFMediaSink`+`IMFStreamSink`+`IMFActivate` for MKV/WebM/MP4/MOV/AVI/OGG/ASF via FFmpeg muxers — stream-copy compressed samples or encode raw NV12/RGB32/PCM to container-appropriate codecs, `IMFByteStream` output supported. The app-local MF shim `IMFSinkWriter` gained the same container routing (MKV/WebM stream-copy + encode verified by re-opening).
> - **Real font engine**: embedded/system TTF/OTF/TTC + bare CFF — glyf/CFF Type2 outlines, cmap, hmtx, kern + GPOS kern, GSUB ligatures + Arabic joining forms, combining marks, basic bidi (Hebrew/Arabic RTL, lam-alef), `@font-face` data-URI, system-font discovery/substitution. PDF/SVG/EPS text now renders with real glyphs; stroke font is last fallback only.
> - **Encrypted + object-stream PDF**: xref streams, ObjStm, Standard security R2–R6 (RC4/AES-128/AES-256, user/owner password via `--pdf-password=<pw>` or `STARPLAYER_PDF_PASSWORD`), DCTDecode/JPX/CCITT images via FFmpeg, Type3 fonts, tiling/shading patterns, mesh shading, ExtGState soft masks.
> - **SVG filters + images + markers + patterns**: feGaussianBlur/feColorMatrix/feComposite/feBlend/feOffset/feFlood/feMerge/feDropShadow/feTurbulence/feComponentTransfer/feMorphology/feConvolveMatrix/feDisplacementMap/feTile/feImage, `<image>` (data-URI + relative file; absolute/file:// gated by `STARPLAYER_SVG_ALLOW_EXTERNAL=1`, http not fetched), `<marker>`, proper `<pattern>` tiling, luminance/alpha masks.
> - **Honest gaps**: real-GPU DXGI zero-copy and NVENC/QSV/AMF encode unverified (Wine proves async flow + CPU fallback); JBIG2 PDF images skipped with warning; basic bidi only (no UAX #9 embeddings, no GPOS mark positioning, no complex Indic shaping); WOFF/WOFF2 and CFF2/color fonts unsupported; PDF mesh shading types 6/7 not rendered; shim still has no media session/topology/capture/renderers/DRM; real-Windows Movies & TV/Photos/Paint/Explorer and x86 runtime unverified (Wine-tested); XP installer not rebuilt this release.
>
> **Previously in v2.8.0 (Build 20261220) — SVG/PDF WIC Rasterizer + Metadata, Per-Codec MFTs + App-Local MF Shim:**
> - **SVG/SVGZ/PDF/EPS in WIC**: native dependency-free rasterizer (no external libs) registered as WIC decoder aliases (`.svg/.svgz` image/svg+xml, `.pdf` application/pdf, `.eps/.ps` application/postscript) + Explorer thumbnails. SVG: paths/shapes/groups/use/transforms/fill/stroke/gradients/clip/CSS, alpha preserved. PDF: multi-page = multi-frame WIC, Flate/LZW/ASCII filters, content-stream painting, text (built-in stroke font, ToUnicode), Flate/raw images + SMask; encrypted/object-stream PDFs and DCTDecode/JPX/JBIG2 images are reported/skipped honestly. EPS: basic PostScript path/paint/text subset.
> - **Metadata embedding + extraction**: WIC encoder `IWICMetadataQueryWriter` (frame + encoder) embeds EXIF/XMP/ICC into JPEG/PNG/WebP/TIFF/GIF on Commit (tags auto-build EXIF/XMP; AVIF/HEIC/JXL tags via FFmpeg container metadata); decoder extracts EXIF/XMP/ICC blobs + embedded JPEG thumbnail (`GetThumbnail`, `GetColorContexts` with real ICC profile) for JPEG/PNG/WebP/TIFF/GIF. TIFF multipage encode implemented (native multi-IFD writer).
> - **Per-codec MFT split**: decoder MFTs split into per-family CLSIDs (H.264, HEVC, AV1, VP9/VP8, MPEG, VC-1/WMV, ProRes, DNx, CineForm, MJPEG/DV, Theora/Dirac, VVC/EVC/AVS, legacy video; AAC, MP3, Opus, Vorbis, FLAC, ALAC, AC-3/E-AC-3, DTS, WMA, lossless, DSD, speech audio), runtime-probed against FFmpeg, individually enable/disable (`--mft-list`, `--mft-enable=<family>`, `--mft-disable=<family>`, persisted config), family-restricted `SetInputType`/`GetInputAvailableType`. Generic universal MFTs kept as fallback.
> - **App-local MF shim pack** (`mf-shim/` in portable + optional installer task): `mfplat.dll`/`mf.dll`/`mfreadwrite.dll` implementing a common Media Foundation API subset over FFmpeg (MFStartup, media types/samples/buffers, MFTEnumEx/RegisterLocal, byte streams, source resolver, IMFSourceReader with decode to NV12/RGB32/PCM, basic sink writer) for Windows **N / LTSC / Server / WinPE** where MF is absent — copy beside the app, **never** into System32. Supported/unsupported API list in `src/MfShim/README-MF-SHIM.md`; media-session/topology/DXVA/DRM are honest `E_NOTIMPL` stubs.
> - **Honest gaps**: text rendering uses a built-in stroke font (legible, not real font shaping); SVG `<image>`/patterns/filters/masks approximated or skipped; PDF JPEG/JPX/JBIG2/CCITT images skipped with warning; JXL animation encode not implemented; metadata thumbnail extracted but not re-embedded; real-Windows Movies & TV/Photos/Paint behaviour unverified (Wine-tested).
>
> **Previously in v2.7.0 (Build 20261219) — Replace Media Foundation + WIC Everything:**
> - **Media Foundation replacement layer**: `IMFByteStreamHandler` + `IMFMediaSource`/`IMFMediaStream` (compressed samples, seeking, rate control) registered for 60+ containers stock MF can't open (MKV, WebM, AVI, MOV, FLV/F4V, TS/M2TS, OGG/OGV, RM/RMVB, VOB, MXF, GXF, ASF/WMV, MP4/M4V/M4A, FLAC, Opus, APE, WavPack, TTA, MPC, SHN, OFR, MKA, AC3/DTS/EAC3, AIFF, CAF, DSD DSF/DFF...), so Media Foundation apps (Movies & TV, new WMP, UWP MediaPlayer) can open them through StarPlayer's FFmpeg engine. `IMFSchemeHandler` for http/https/hls/dash/rtsp/rtmp/mms. x64 + x86 (Wow6432Node), reversible.
> - **Encoder + processor MFTs**: H.264/HEVC/AV1/VP9 video and AAC/Opus/FLAC audio encoders (`MFT_CATEGORY_VIDEO_ENCODER`/`AUDIO_ENCODER`, registered only when the FFmpeg encoder exists at runtime) and a video-processor MFT (scale/color-convert/rotate via swscale).
> - **Replace modes** in Codec Manager + CLI (`--replace-mode=stock|star-preferred|star-only`, `--restore-stock-codecs`, `--test-mf`): *Star Preferred* registers everything with stock fallback; *Star Only* additionally backs up then disables stock MF byte-stream/scheme handlers for claimed formats (backup in `%ProgramData%\StarPlayer\stock-codecs-backup.txt`, one-click restore). Stock decoder MFTs are reported, not unregistered (no safely reversible documented disable). System32 `mfplat.dll`/`mf.dll`/`windowscodecs.dll` are never touched; PlayReady/Widevine/HDCP DRM playback is **not** replaced.
> - **More decoder subtypes** (registered only if FFmpeg has the decoder): AVS2/AVS3, EVC, LCEVC, ProRes RAW, WebP/JXL/QOI/AVIF stills, AC-4, MPEG-H, DSD, xHE-AAC.
> - **WIC everything — decoder**: stock formats too (PNG/APNG, JPEG/JPEG-LS/MPO, BMP/DIB, GIF, TIFF, ICO/CUR) plus KTX2, MNG/JNG, XCF, DICOM, XBM, JPEG XR, and complete Camera RAW (CRW, MRW, ERF, KDC/DCR, MOS, IIQ, 3FR, FFF, RWL, NRW, BAY added to DNG/CR2/CR3/NEF/ARW/ORF/RW2/RAF/PEF/SRW/X3F) — 80+ extensions with magic patterns, multi-frame (GIF/APNG/WebP/TIFF/ICO), metadata query reader (container/stream tags + EXIF/XMP/ICC blobs) and embedded thumbnail access.
> - **WIC everything — encoder** (new): `IWICBitmapEncoder` with per-container alias CLSIDs so `CreateEncoder(container)` resolves StarPlayer for PNG, JPEG, BMP, GIF, TIFF, WebP, AVIF, HEIC/HEIF, JPEG XL, QOI, TGA, OpenEXR and DPX (only formats whose FFmpeg encoder exists at runtime; ImageQuality/Lossless options honoured). Paint/Photos "Save as" gains these formats.
> - **Honest gaps**: SVG/PDF/EPS rasterisation not implemented; TIFF multipage *encode* and JXL animation encode not implemented; no metadata embedding on WIC encode; MF/WIC behaviour inside Movies & TV/Photos/Paint on real Windows is unverified (Wine-tested only — see release notes).
>
> **Previously in v2.6.1 (Build 20261213) — `starplayer` & Optional `wmplayer` (WMP Replacement) Aliases:**
> - **`starplayer` Global Command Alias (`--register-alias`)**: Available across Windows 11/10/7 & Windows XP SP3 via Windows App Paths + CLI shim (`%LOCALAPPDATA%\Microsoft\WindowsApps\starplayer.cmd` / `%SystemRoot%\starplayer.cmd`) so typing `starplayer [file]` works from Win+R, CMD, PowerShell, and Terminal.
> - **Optional `wmplayer` Alias & Reversible Windows Media Player Replacement (`--register-wmplayer` / `--unregister-wmplayer`)**: Opt-in checkbox in both the **Inno Setup Installers** (x64, x86, WinXP) and **Codec Manager** — backs up original WMP App Paths, maps `wmplayer` (Win+R & CLI) and redirects `wmplayer.exe` via Image File Execution Options (IFEO) straight into StarPlayer with full legacy WMP switch parsing (`/play`, `/open`, `/prefetch:*`), cleanly restored on uncheck or uninstall.
>
> **What's New in v2.6.0 (Build 20261213) — Universal Media Foundation & WIC Codecs, Full VLC Parity & CyberLink PowerDVD Suite:**
> - **Universal Windows Media Foundation (MFT) Codec Pack**: Expanded system-wide MFT decoders to **50+ Video FourCCs** (H.264/AVC, H.265/HEVC, AV1, VVC/H.266, VP9/VP8/VP6, Theora, MPEG-1/2/4, Xvid/DivX, WMV1–3/VC-1, Apple ProRes 422/HQ/LT/Proxy/4444/XQ, Avid DNxHD/DNxHR, GoPro CineForm, MJPEG, DV/DVCPRO, HuffYUV, FFV1, UtVideo, Dirac, JPEG 2000, RealVideo 3/4, Cinepak, Indeo, Bink) and **29 Audio Subtypes** (Opus, FLAC, ALAC, Vorbis, Dolby AC-3, E-AC-3, TrueHD/MLP, DTS/DTS-HD, WavPack, Monkey's Audio APE, TTA, Musepack, AAC, MP3/MP2, WMA Standard/Pro/Lossless, AMR-NB/WB, Speex, MS/IMA ADPCM, A-Law/u-Law, GSM, Cook), dynamically verified against FFmpeg at registration.
> - **Universal Windows Imaging Component (WIC) Image & Camera RAW Pack**: Expanded system-wide WIC decoder & Explorer thumbnails to **48 image & RAW formats** (WebP, AVIF, HEIC/HEIF/HIF, JPEG XL, APNG, OpenEXR, DPX, Kodak Cineon, QOI, PSD/PSB, DDS, Khronos KTX, Radiance HDR, JPEG 2000 JP2/J2K/J2C, Netpbm/PFM, TGA, PCX, SGI, Sun Raster, FITS, IFF/ILBM, XPM, and Camera RAW `.dng`/`.cr2`/`.cr3`/`.nef`/`.arw`/`.orf`/`.rw2`/`.raf`/`.pef`/`.srw`/`.x3f`, up to 256 MB).
> - **Universal Explorer Thumbnails, Icons & Preview Pane Option (112+ Formats)**: Selectable in both the Inno Setup Installer (`[Tasks]`) and Codec Manager — registers `IThumbnailProvider` & `IPreviewHandler` across all **44 video/disc formats**, **20 audio formats** (with instant embedded album cover art decoding), and **48 image & Camera RAW formats** (with true alpha-channel transparency preservation).
> - **Full VLC Feature Parity (`Ctrl+Shift+E` / `Ctrl+Alt+L`)**: Real-time **Hue (`-180°..+180°`) & Gamma (`0.25..3.00`)**, **Interactive Video Cropping** (`Alt+C` presets + custom pixel crop), **Interactive 360° VR Equirectangular Viewer** (drag mouse to pan/tilt yaw & pitch, `Ctrl+Wheel` FOV zoom), **Marquee Text & Live Clock Overlay** (`%H:%M:%S`), **Volume Over-Amplification up to 200%** (soft-clipped), **Stereo Channel Modes** (`Normal`, `Reverse`, `Left`, `Right`, `Mono`), **2-Stage Dynamic Range Compressor**, **Audio/Subtitle Track Sync**, **DirectShow Webcam / Capture Device Open**, and **VLC Messages & MFT/WIC Codec Inspector**.
> - **CyberLink PowerDVD TrueTheater Suite (`Ctrl+Alt+P`)**: Multi-stage real-time **TrueTheater HDR** (SDR→HDR luminance expansion + BT.2020 gamut lift), **TrueTheater Color** (skin-tone-safe vibrancy), **TrueTheater Lighting / CLEV** (adaptive shadow lift), **TrueTheater HD** (edge-directed super-resolution), **TrueTheater Denoise**, **Split-Screen Compare (`Original | TrueTheater`)**, **TrueTheater Audio Acoustic Environments** (`Living Room`, `Cinema Theater`, `Stadium`, `Headphone Studio`) + **TrueTheater Bass Boost**, **PowerDVD Say-It-Again (`Alt+Backspace`, -6s jump + temporary Dialogue Clarifier & subtitles boost)**, **PowerDVD TV / 10-Foot Cinema Mode (`Ctrl+Alt+C`)**, and **DVD / Blu-ray (`VIDEO_TS` / `BDMV` / `.iso` / Optical Drive) Disc Playback**.
>
> **Previously in v2.5.0 (Build 20261213) — SVP (SmoothVideo Project) Suite:**
> - **Real-Time SVP Motion-Compensated Frame Rate Conversion (MEMC, `Ctrl+Alt+S`)**: Converts any 24/25/30 fps video in real time to **60 / 120 / 144+ fps**, **2x / 3x**, or **Auto Screen Refresh Rate** via bidirectional optical-flow block motion estimation, automatic scene-cut guards, configurable artifact masking (`Disabled` / `Weak` / `Normal` / `Strong`), **Demo Mode Split-Screen** (`Original | SVP`, `Alt+M`), and a live **Optical Flow Motion Vector Overlay**.
> - **SVP Video Profiles System**: Dedicated automatic & manual profiles (`Auto` by resolution & FPS, `Cinema / Film 24 fps`, `Anime / Cel-Edge`, `Sports & Action`, `4K Performance`, and `Uniform Max Smoothness`).
> - **SVP Black Bars Detection & Auto-Crop + SVPlight Ambient Lighting (`Alt+O`)**: Automatically detects letterbox/pillarbox black bars, crops them to fill ultrawide/widescreen displays, or illuminates them with **SVPlight** 16-zone edge-sampled outer/ambient lighting (`Fill Black Bars` or `4-Side Ambient Frame Glow`, adjustable 30–100% intensity).
> - **SVPcode One-Click HFR Transcoder & SVPcast Live LAN Streaming**: Permanently convert any video to true 60 fps or 120 fps MP4 using FFmpeg optical-flow `minterpolate` directly from the SVP Control Panel or Tools menu, and stream live SVP-rendered high-frame-rate video to iOS, Android, iPad, or Smart TV browsers over Wi-Fi via **SVPcast** (`/svpcast` + `/stream/hfr.jpg` + `/api/svp`).
>
> **Previously in v2.4.0 (Build 20261211):**
> - **True In-Taskbar Player Bar (@MAX Tray Player Mode, `Ctrl+Alt+T`)**: Lives directly inside the Windows Taskbar (`Shell_TrayWnd`) beside the clock with Normal & Compact modes, 8-bar Mini-Spectrum LED meter, draggable horizontal positioning, light/dark taskbar theme matching, drag-and-drop playback, Start-menu Quick Playlist popup, System-Wide Global Media Hotkeys (`Ctrl+Alt+Space/Arrows`), and a translucent Floating "Play Info" popup with embedded Album Cover Art, clickable ★1–5 Star Ratings & ♥ Favorites.
> - **JPLAY Audiophile Engine Suite (`Ctrl+Alt+J` / `Ctrl+Alt+H`)**: 5 playback engines (`Standard`, `Classic`, `River`, `Xtream`, `ULTRAstream`), Event-Driven WASAPI Exclusive Mode (native sample rate + 32-bit/24-bit/16-bit TPDF dither), DAC Link frequency (`10–1000 Hz`), Bit-Perfect Pure Direct Path, Full-Track Memory Playback (`VirtualAlloc` + `VirtualLock`, zero disk I/O + next-track RAM pre-fetch), Integer-Multiple Hi-Res Upsampling (`2x`/`4x`), DSD (`.dsf`/`.dff`) support, Polarity Inversion (`180°`), Safe JPLAY Hibernate Mode (`Esc`/click to wake), Output Device (DAC) picker, Smart Headphone↔DAC Auto-Switch, and Dual-PC LAN JPLAY Remote control.
> - **Audiophile & Pro Video Toolkit**: ReplayGain (Track/Album EBU R128), 6 Headphone AutoEQ Parametric Profiles (Harman, HD 650, XM5, Tube, Studio), Real-Time Karaoke / Vocal Remover (`Alt+K`), WAV FIR Impulse Response Convolver, Adobe `.cube` 3D LUT Color Grading, Broadcast Video Scopes (Luma Waveform & RGB Parade, `Alt+W`), Auto-Skip Intro & Credits Chapters, True Gapless Playlist Transitions, and Instant Smart Media Library (`Alt+L`).

---

## Table of Contents
1. [Overview](#overview)
2. [Key Features](#key-features)
   - [10 Iconic Modern & Retro Skins](#10-iconic-modern--retro-skins)
   - [Sony Mobile BRAVIA Engine & X-Reality Suite](#sony-mobile-bravia-engine--x-reality-suite)
   - [Playlist Manager & File Drawer](#playlist-manager--file-drawer)
   - [Instant Frame Snapshot & Clipboard Capture](#instant-frame-snapshot--clipboard-capture)
   - [Picture-in-Picture Mini-Player Mode](#picture-in-picture-mini-player-mode)
   - [Real-Time 16-Band Audio FFT Spectrum Analyzer](#real-time-16-band-audio-fft-spectrum-analyzer)
   - [RealTrimmer Video Trimmer](#realtrimmer-lossless-video-trimmer)
   - [Animated GIF Maker & Storyboard Generator](#animated-gif-maker--storyboard-generator)
   - [Audio Ripper, Graphic EQ & Night Mode](#audio-ripper-graphic-eq--night-mode)
   - [RealDownloader Web Video / Audio Downloader](#realdownloader-web-video--audio-downloader)
   - [Playback Speed Control & WSOLA Pitch Preservation](#playback-speed-control--wsola-pitch-preservation)
   - [Jump-to-Time & Chapter Navigation](#jump-to-time--chapter-navigation)
   - [One-Click Video Recorder](#one-click-video-recorder)
   - [PotPlayer Mouse Gestures](#potplayer-mouse-gestures)
   - [SHOUTcast / Icecast Radio Browser](#shoutcast--icecast-radio-browser)
   - [MilkDrop-Style Fullscreen Visualizer](#milkdrop-style-fullscreen-visualizer)
   - [Online Subtitle Auto-Search](#online-subtitle-auto-search)
   - [Sleep Timer & After-Playback Actions](#sleep-timer--after-playback-actions)
   - [Named Bookmarks & Notes (Persistent)](#named-bookmarks--notes-persistent)
   - [Synced Lyrics (.lrc)](#synced-lyrics-lrc)
   - [Fullscreen Refresh-Rate Switching](#fullscreen-refresh-rate-switching)
   - [Burst Frame Capture & JPEG Snapshots](#burst-frame-capture--jpeg-snapshots)
   - [GIF Export Options](#gif-export-options)
   - [Radio Station Recorder](#radio-station-recorder)
   - [Dual-Video Comparison (A|B Split)](#dual-video-comparison-ab-split)
   - [Custom EQ Preset Editor](#custom-eq-preset-editor)
   - [Subtitle Style (Bold & Outline)](#subtitle-style-bold--outline)
   - [Explorer Context Menu: Play / Enqueue](#explorer-context-menu-play--enqueue)
   - [AppBar Dock Mode](#appbar-dock-mode)
   - [Audio CD Playback & AutoPlay](#audio-cd-playback--autoplay)
   - [Extended Lossless Formats & Update Check](#extended-lossless-formats--update-check)
   - [PotPlayer Noise Reduction & Clarity Suite](#potplayer-noise-reduction--clarity-suite)
   - [QuickTime 7 Pro Controls & Shuttle](#quicktime-7-pro-controls--shuttle)
   - [Interactive In-App Tutorial (F1)](#interactive-in-app-tutorial-f1)
   - [Windows Explorer Preview Handler & Thumbnailer](#windows-explorer-preview-handler--thumbnailer)
3. [Keyboard Shortcuts Cheatsheet](#keyboard-shortcuts-cheatsheet)
4. [Versioning & Executable Filenames](#versioning--executable-filenames)
5. [Installation & Setup](#installation--setup)
   - [Graphical Setup Wizard](#graphical-setup-wizard)
   - [Silent / Automated Deployment](#silent--automated-deployment)
   - [Portable Mode](#portable-mode)
   - [Windows Explorer Shell Extension Registration](#windows-explorer-shell-extension-registration)
6. [Building From Source](#building-from-source)
7. [Architecture & Directory Layout](#architecture--directory-layout)
8. [License](#license)

---

## Overview

**StarPlayer** is a lightweight, ultra-fast Windows desktop media player and Explorer shell extension written in modern C++ (C++17). It is designed from the ground up to eliminate all dependencies on legacy Windows Media Player (`wmp.dll`), DirectShow filter graphs, or Media Foundation quirks.

Under the hood, StarPlayer combines **FFmpeg** multi-threaded decoding, a custom **Direct3D 11** hardware-accelerated video rendering engine, **WASAPI** shared-mode audio streaming, and high-performance pixel shaders for real-time video processing.

---

## Key Features

### 10 Iconic Modern & Retro Skins
Switch instantly between 10 meticulously crafted skins by pressing <kbd>K</kbd> or through the right-click context menu (`View -> Skin`):
1. **Modern Dark (Default)**: Sleek obsidian black with electric blue progress bars and translucent frosted overlays.
2. **Retro WMP Classic**: Windows Media Player 11 aero glass gradient with center radial cyan play button and glowing progress bar.
3. **Cyberpunk Neon**: High-contrast synthwave aesthetic featuring hot magenta borders, cyan sliders, and glowing retro indicators.
4. **RealPlayer Carbon & Cyan**: Sapphire gradient transport bar with classic silver buttons, RealVideo badge indicators, and RealTrimmer branding.
5. **PotPlayer Onyx & Amber**: Pitch-black background with golden amber accents, dark tooltips, and shortcuts directly integrated into menu headers.
6. **KMPlayer Royal Violet & Obsidian**: Deep imperial violet theme with golden amber trim, rounded pill transport clusters, and floating audio HUD.
7. **Winamp Classic (Matrix Green)**: Iconic matrix green LED time readout, neon green spectrum equalizer, and classic Winamp transport clustering.
8. **VLC Minimalist (Safety Orange)**: Clean functionalist slate gray palette with signature VLC cone emblem and safety orange scrubber bar.
9. **QuickTime 7 Pro Brushed Aluminum**: Realistic brushed aluminum gradient, chrome beveled pill transport, signature QuickTime **Q** badge, digital cobalt LCD timecode (`00:01:23:14`), and in/out loop handles.
10. **Sony Xperia Album (Obsidian & BRAVIA Engine)**: Inspired by Sony Xperia Album (`com.sonyericsson.album`), featuring a deep obsidian slate finish, official Sony Album multi-color shutter aperture badge, floating circular teal action play button, and interactive on-screen Sony BRAVIA Engine status pill.

### Sony Mobile BRAVIA Engine & X-Reality Suite
Ported directly from Sony Xperia Album's native Image Quality Improver (IQI) architecture into hardware-accelerated Direct3D 11 shaders (<kbd>Shift + B</kbd> or right-click `Video -> Pixel Shaders`):
- **Sony Mobile BRAVIA Engine 1**: Dynamic S-curve contrast expansion + Sony Triluminos Live Colour saturation enhancement + unsharp edge masking.
- **Sony Mobile BRAVIA Engine 2 (IQI 2)**: Adaptive 256-level histogram tonecurve contrast + deep black level expansion + selective memory color boost for human skin tones, foliage greens, and atmospheric sky blues + spatial noise reduction.
- **Sony X-Reality for Mobile**: Multi-band super-resolution texture detail synthesis with edge-gradient separation and anti-ringing Laplacian high-frequency enhancement.
- **Interactive On-Screen BRAVIA Pill**: Click the live BRAVIA badge on the control bar to cycle between `BRAVIA 1`, `BRAVIA 2`, `X-REALITY`, and `BRAVIA OFF` with real-time OSD feedback.

### Playlist Manager & File Drawer
- **Drawer Slide-Out (<kbd>F6</kbd> / <kbd>Ctrl + L</kbd>)**: Interactive acrylic slide-out queue displaying track numbers, durations, and active playback items.
- **Controls & Modes**: One-click Shuffle (<kbd>⤨</kbd>) and 3-state Repeat modes (Track Repeat <kbd>R1</kbd>, Playlist Repeat <kbd>ALL</kbd>, or Off <kbd>OFF</kbd>).
- **Track History & Jumping**: Smooth scrolling, instant click-to-play, and bookmark/chapter track navigation (<kbd>Ctrl + N</kbd> / <kbd>Shift + B</kbd>).

### Instant Frame Snapshot & Clipboard Capture
- **Save to File (<kbd>Ctrl + E</kbd>)**: Captures the exact pristine video frame at full native resolution and saves as a PNG in `%USERPROFILE%\Pictures\StarPlayer\` with OSD notification.
- **Copy Frame Image to Clipboard (<kbd>Ctrl + C</kbd>)**: Immediately copies the current frame as a 32-bit Device Independent Bitmap (`CF_DIBV5`) to the Windows clipboard for instant pasting into Discord, Slack, Photoshop, or messaging apps.
- **Copy File Reference (<kbd>Ctrl + Shift + C</kbd>)**: Copies the full file path and Windows Explorer drop payload (`CF_HDROP`).

### Picture-in-Picture Mini-Player Mode
- **Compact Floating Window (<kbd>Ctrl + M</kbd>)**: Borderless, 16:9 floating window pinned **Always-on-Top** in the corner of your screen.
- **Draggable Frosted Header**: Minimalist frosted glass header bar with title, Restore (<kbd>⤢</kbd>), and Close (<kbd>✕</kbd>) buttons. Click and drag anywhere on the header to move the mini-player.

### Real-Time 16-Band Audio FFT Spectrum Analyzer
- **Audio Visualizer (<kbd>Ctrl + V</kbd>)**: 16-band real-time audio spectrum analyzer rendered above the transport bar.
- **Dynamic Physics**: Peak meter bars, smooth gravity falloff, and floating spark indicators with custom color schemes for each skin.

### RealTrimmer (Lossless Video Trimmer)
Trim any video clip with zero quality loss and no generational degradation:
1. Play the video and press <kbd>[</kbd> to set **Loop / Cut In-Point A**.
2. Seek to the desired end and press <kbd>]</kbd> to set **Loop / Cut Out-Point B**.
3. Press <kbd>Ctrl + T</kbd> (or right-click `Video -> Lossless Trim & Cut Segment`).
4. RealTrimmer cuts the segment losslessly via stream-copying in under **1 second**, saving `<name>_trim_<start>s_<end>s.<ext>` right beside your original file.

### Animated GIF Maker & Storyboard Generator
- **Instant GIF Export (<kbd>Ctrl + G</kbd>)**: Exports the selected [A-B] segment into an optimized, high-fps animated GIF (`<name>_clip.gif`).
- **Storyboard Sheet Creator**: Generates a high-resolution contact sheet montage displaying timestamped thumbnail frames across the entire video — each cell is now decoded at its own timestamp from a separate extraction context, so all 16 cells show distinct frames (previously every cell showed the current frame). The seek-bar hover preview shows the real frame under the cursor for local files.

### Audio Ripper, Graphic EQ & Night Mode
- **Lossless Audio Extraction (<kbd>Ctrl + Shift + A</kbd>)**: Extract soundtrack streams directly into standalone audio files (`.mp3`, `.aac`, `.flac`).
- **10-Band Graphic Equalizer (<kbd>F3</kbd>)**: 10 audio frequency sliders (31Hz, 62Hz, 125Hz, 250Hz, 500Hz, 1kHz, 2kHz, 4kHz, 8kHz, 16kHz) with presets for Rock, Pop, Jazz, Classical, and Vocal Boost.
- **Night Mode Compressor (<kbd>Ctrl + Shift + N</kbd>)**: Dynamic range compressor and vocal boost that clarifies quiet whisper dialogue while dampening loud explosions and gunshots.

### RealDownloader Web Video / Audio Downloader
Port of RealPlayer's web media download panel, powered by the bundled `ffmpeg.exe` (no yt-dlp dependency):
- **Open (<kbd>Ctrl + Shift + D</kbd> or right-click `Tools -> Download Web Video / Audio...`)**: Auto-fills the URL box from an `http(s)://`, `rtsp://`, `rtmp://`, `mms://` or `ftp://` link found in the clipboard.
- **Stream Protocols**: Direct HTTP MP4/MKV/WebM, HLS (`.m3u8`), DASH (`.mpd`), RTSP (IP cameras), RTMP and MMS streams.
- **Output Formats**: MP4 (with `+faststart`), MKV (lossless stream copy), WebM, or audio-only MP3 / AAC / FLAC / WAV.
- **Live Progress**: Real-time percentage parsed from ffmpeg's stderr (`Duration` / `time=`), with marquee mode while probing and a Stop button that terminates the running download.
- **Auto Reconnect**: `-reconnect_streamed` handling with a 5-second reconnect cap for flaky networks; finished downloads can be opened in StarPlayer directly from the completion prompt.

### Playback Speed Control & WSOLA Pitch Preservation
- **Speed Range 0.25x–4x (<kbd>Shift + [</kbd> / <kbd>Shift + ]</kbd> in 0.25x steps, <kbd>Backspace</kbd> resets)**: Video pacing and audio stay in sync — the audio pipeline now resamples to follow the playback rate.
- **WSOLA Pitch Preservation (<kbd>Shift + P</kbd>)**: Synchronized overlap-add time-stretching (±7.8 ms correlation seek, 42 ms Hann windows) keeps voices at natural pitch at any speed. Toggle it off for classic "tape mode" where pitch shifts with speed.
- Works identically on the WASAPI (Win10/11) and DirectSound (Windows XP SP3) audio backends.

### Jump-to-Time & Chapter Navigation
- **Jump to Time (<kbd>Alt + T</kbd>)**: Accepts `HH:MM:SS`, `MM:SS`, or plain seconds and seeks instantly.
- **Embedded Chapter Support**: MKV (Matroska) and MP4 chapter atoms are parsed at open time.
- **Chapter List Dialog (<kbd>Ctrl + Shift + H</kbd>)**: Scrollable list with start times and titles; double-click or "Play Chapter" seeks; the current chapter is highlighted.
- **Chapter Menu & OSD**: A `Playback -> Chapters` submenu lists up to 30 chapters for one-click seeking, and crossing a chapter boundary during playback shows a "Chapter N: Title" on-screen display. Chapter tick marks are drawn on the seek bar.

### One-Click Video Recorder
- **Record Current Video / Stream (<kbd>Ctrl + Shift + R</kbd> or `Tools -> Record`)**: Captures the playing source to a new file via the bundled ffmpeg with pure stream copy — no re-encode, no quality loss.
- Local files are recorded from the current playback position; live streams (HTTP / HLS / RTSP / RTMP) are recorded from the moment you press the key.
- Stops gracefully via ffmpeg's stdin (`q`) so the MP4 container is properly finalized, saved beside the original file or to `Videos\StarPlayer\` for streams, with OSD + tray notification on completion.
- **Screen / Desktop Recording** (`Tools -> Record Screen / Desktop (30 fps)`): captures the whole desktop via ffmpeg's gdigrab at 30 fps with automatic encoder selection (libx264 `ultrafast` when available, mpeg4 fallback) to `Videos\StarPlayer\screen_<timestamp>.mp4`. Stop it from the same menu item or with <kbd>Ctrl + Shift + R</kbd>.

### PotPlayer Mouse Gestures
- **Enable via `View -> Mouse Gestures (Right-Drag)`** (preference persisted in the registry).
- Hold the right button and drag: → / ← seek ±10 s, ↑ / ↓ volume ±5%, ↑↓ stop, ↓↑ play/pause, ↑→ next track, ↑← previous track, ↓→ speed up, ↓← slow down, →← always-on-top, ←→ fullscreen. A live on-screen arrow trail previews the gesture; a plain right-click still opens the context menu.

### SHOUTcast / Icecast Radio Browser
- **Open (<kbd>Ctrl + Shift + U</kbd> or `File -> Radio Browser`)**: Fetches the public Icecast YP directory (`dir.xiph.org/yp.xml`) with a genre filter (Pop, Rock, Jazz, Electronic, Classical, News, Talk and more) and instant double-click tuning.
- **Offline Cache**: The last directory snapshot is cached to `%APPDATA%\StarPlayer\radio_cache.xml`, so the list opens instantly and works offline; manual stream URLs can always be entered directly.

### MilkDrop-Style Fullscreen Visualizer
- **Toggle (<kbd>Ctrl + Shift + V</kbd>), Cycle Presets (<kbd>Ctrl + Alt + V</kbd>)**: Five GPU-friendly GDI presets rendered over the whole window with persistent motion trails via per-pixel-alpha fading and bass-beat detection:
  1. **Spectrum Tunnel** — rotating radial spectrum bars with beat-reactive rings.
  2. **Neon Oscilloscope** — triple-pass glowing waveform trace.
  3. **Particle Storm** — beat-spawned particle bursts with bass meter.
  4. **Matrix Rain** — 48 frequency-driven falling glyph columns.
  5. **Plasma Bars** — mirrored spectrum with hue-cycling gradient and floor flash.

### Online Subtitle Auto-Search
- **Open (<kbd>Ctrl + Shift + S</kbd> or `Subtitles -> Auto-Search Subtitles Online...`)**: Computes the industry-standard SubDB hash (MD5 of the first and last 64 KiB) of the loaded media file and queries `api.thesubdb.com` in a background thread.
- Found languages are listed by name; one click downloads the `.srt` next to the media file (`<name>.<lang>.srt`) and loads it into the player immediately.

### Sleep Timer & After-Playback Actions
- **Open (<kbd>Ctrl + Shift + T</kbd> or `Tools -> Sleep Timer`)**: Arm a timer for 15/30/45/60/90/120 minutes, or choose **"After current file finishes"**.
- **Actions**: stop playback, exit StarPlayer, or shut down the computer (with proper `SeShutdownPrivilege` handling and a 60-second on-screen warning before the deadline).

### Named Bookmarks & Notes (Persistent)
- **Add a named bookmark at the playhead (<kbd>Ctrl + Alt + B</kbd> or `Playback -> Add Named Bookmark / Note Here...`)**: Name it and attach a free-text note ("32:15 — good example of the technique").
- **Manager (<kbd>Ctrl + Shift + B</kbd>)**: A three-column list (Time / Name / Note) with Jump (double-click), Edit, Delete, Clear All, and **Export .txt**.
- **Seekbar hover tooltips**: Hovering near a bookmark or chapter tick shows its name (and note) in the preview card, on every skin.
- **Jump OSD**: <kbd>PageUp</kbd>/<kbd>PageDown</kbd> marker jumps announce the bookmark or chapter name on screen ("Bookmark: Explanation part").
- **Text export**: `Tools -> Export Bookmarks to Text File` (or the manager's Export button) writes `<name>_bookmarks.txt` beside the video with every timestamp, name and note — so annotations travel with the file.
- **Persistence**: Bookmarks (position + name + note) are stored per media file in the registry and restored automatically on reopen; entries from v1.10 (position-only) migrate transparently.

### Synced Lyrics (.lrc)
- **Winamp-heritage lyrics**: If a `<name>.lrc` file sits beside the audio file, it is loaded automatically (or via `Subtitles -> Load Synced Lyrics File`, <kbd>Ctrl + Shift + Y</kbd>).
- **Display**: The current line renders large in cyan at two-thirds height with a soft shadow, and the upcoming line is previewed dimmed below it — across all 10 skins.

### Fullscreen Refresh-Rate Switching
- The authentic MPC-HC / PotPlayer judder fix: `View -> Fullscreen Refresh Rate` offers **Auto (match the video's FPS)** or fixed 24 / 30 / 50 / 60 Hz.
- Entering fullscreen switches the display mode via `ChangeDisplaySettingsEx` (XP-compatible); leaving fullscreen always restores your native mode. The choice persists across sessions.

### Burst Frame Capture & JPEG Snapshots
- **Burst Capture (<kbd>Alt + E</kbd> or `Tools -> Burst Capture Frames`)**: Extracts the A–B loop (or a 10-second window from the playhead) into timestamped PNG stills at 2 fps via ffmpeg, saved into `<name>_burst_<start>s\` beside the video.
- **Snapshot formats**: <kbd>Ctrl + E</kbd> now saves true PNG via GDI+; `Ctrl + Alt + E` captures JPEG (quality 92). Both still copy the frame to the clipboard.

### GIF Export Options
- `Tools -> Export Animated GIF Clip` now opens an options dialog before encoding: frame rate (8–24 fps), width (256–960 px), and playback speed (0.5x–2x). Last-used settings persist in the registry.

### Radio Station Recorder
- The Radio Browser gained a **Record** button: one click captures the selected Icecast/SHOUTcast broadcast to `Videos\StarPlayer\` through the same stream-copy recorder used for videos (graceful finalize, tray notification on stop).

### Dual-Video Comparison (A|B Split)
- **Start (`Tools -> Compare With Another Video (A|B Split)`)**: pick a second file and the window splits into two letterboxed halves — side A (current video, with audio) and side B (muted), each with its own filename label and a cyan divider.
- **Synced transport**: side B follows A's play/pause automatically and re-syncs whenever drift exceeds 0.4 s, so seeking or pausing A keeps both aligned (useful for comparing two encodes of the same content, or two points in one file — just pick the same file twice).
- Side B runs in its own independent engine instance (own decoder, own renderer), so both sides keep full quality; opening a new file or closing the player ends the comparison.

### Custom EQ Preset Editor
- **Open (<kbd>F3</kbd> or `Audio -> Equalizer Editor (Custom Presets)...`)**: Ten -12...+12 dB sliders (31 Hz-16 kHz) that apply **live** while you drag, pre-loaded with the player's current gains.
- **Start from any fixed preset** (Flat/Rock/Pop/Bass Boost/Vocal/Cinema/Techno), then **Save Preset** with a name — custom presets persist in the registry, appear under `Audio -> Custom EQ Presets`, and can be deleted from the editor. The stats HUD reports the active band setup as "Custom".
- Also fixes a long-standing issue where the equalizer had no audible effect on the Windows XP (DirectSound) build — filter coefficients are now computed there exactly as on WASAPI.

### Subtitle Style (Bold & Outline)
- **`Subtitles -> Subtitle Style`**: Toggle the **bold** font and choose the readability **outline width** (Off / 1 px / 2 px / 3 px). Choices persist in the registry and apply to every skin.

### Explorer Context Menu: Play / Enqueue
- **"Play with StarPlayer (N files)"** and **"Enqueue in StarPlayer"** appear in the Explorer right-click menu for any selected media files (registered via a COM `IContextMenu` handler under `AllFilesystemObjects`; run `register.bat` after building to activate).
- **Play** launches StarPlayer with the whole multi-selection loaded as the playlist; **Enqueue** hands the files to the already-running instance over `WM_COPYDATA` and appends them to the current queue without interrupting playback. Command line: `StarPlayer.exe /enqueue <files...>`.

### AppBar Dock Mode
- **`View -> Dock to Screen Edge (AppBar)`**: the player collapses into a 44 px slim bar docked to the top screen edge via the `SHAppBarMessage` API — maximized windows and other apps respect the reserved space, exactly like a second taskbar (the @Max Tray Player signature feature).
- The bar carries prev/play/pause/next transport, a time readout, and an undock chevron; re-docking repositions automatically when display geometry changes (`ABN_POSCHANGED`).

### Audio CD Playback & AutoPlay
- **`File -> Audio CD (List && Play Tracks)...`**: reads the disc's table of contents (`IOCTL_CDROM_READ_TOC`) and lists all audio tracks with durations.
- **Digital extraction**: pressing Play rips the track digitally (`IOCTL_CDROM_RAW_READ`, 2352-byte CDDA sectors) into a temporary WAV with live progress, then plays it through the normal engine — no analog CD audio cable required, works on modern drives.
- **AutoPlay handlers**: inserting an audio CD or a disc/folder of music files offers "Play with StarPlayer" in the Windows AutoPlay prompt (per-user registration, done automatically on first launch).

### Extended Lossless Formats & Update Check
- **Native lossless coverage** now registered for Explorer and the open-file dialog: `.ape` (Monkey's Audio), `.mpc/.mpp` (Musepack), `.tta` (True Audio), `.wv/.wvc` (WavPack), `.ofr` (OptimFROG), `.shn` (Shorten), `.mka` (Matroska Audio) — all decoded by the built-in FFmpeg engine with no DirectShow dependency.
- **`Tools -> Check for Updates...`**: fetches a plain-text version string (registry-configurable `UpdateUrl`); an automatic check on startup is available by setting `HKCU\Software\StarPlayer\General\CheckUpdates = 1` (once per 24 h, off by default).

### PotPlayer Noise Reduction & Clarity Suite
- **Temporal Noise Reducer (<kbd>Ctrl + M</kbd>)**: Inter-frame temporal recursive integration filter that eliminates flickering grain and high-ISO camera sensor noise in dark scenes without blurring fast motion.
- **3D Noise Reduction / 3DNR (<kbd>Ctrl + N</kbd>)**: Dual-domain filtering combining 3x3 bilateral spatial smoothing with inter-frame temporal averaging for maximum compression artifact suppression.
- **WarpSharp Edge Clarity**: Gradient-adaptive contour edge sharpener ported from PotPlayer/AviSynth that crisps character outlines and text without sharpening background video noise.
- **Adaptive Deblocking**: Boundary detection smoothing filter that removes 8x8 MPEG/H.264 macroblock compression artifacts.
- **Audio Noise Reduction (<kbd>Shift + D</kbd>)**: Dual-stage audio filter eliminating tape hiss (>9.5kHz) and 50/60Hz alternating current ground hum.
- **Voice Emphasis (<kbd>Shift + A</kbd>)**: Parametric speech presence bandpass peaking (+6dB @ 2.4kHz) ensuring dialogue remains crisp and intelligible over music.
- **Crystality Treble Exciter (<kbd>Shift + Y</kbd>)**: High-shelf harmonic exciter (+5dB @ >11kHz) restoring sparkle and air to heavily compressed AAC/MP3 audio.

### KMPlayer Motion-Adaptive Deinterlacing & Digital Pan / Scan
- **Motion-Adaptive Deinterlacer (<kbd>Ctrl + D</kbd>)**: High-fidelity field reconstruction for broadcast TV (`1080i`, `480i`) and interlaced DVD streams (`576i`):
  - **Off**: Native progressive pass-through.
  - **Field Blend**: Blends adjacent scanlines to eliminate horizontal comb tearing.
  - **Bob (Line Doubling)**: Vertical interpolation doubling line density for fluid 60fps output.
  - **Linear Adaptive**: Edge-directed directional gradient deinterlacing preserving slanted contours.
- **Auto-Detection on Open**: When a file opens, StarPlayer samples the first 3 seconds with ffmpeg's `idet` filter in a background thread; if field-coded frames clearly dominate, KMPlayer Linear Adaptive is enabled automatically with an on-screen notice. Any manual deinterlace choice disables detection for that session; the feature can be switched off under `Video -> Auto-Detect Interlaced Video`.
- **KMPlayer Digital Pan & Scan (Screen Zoom)**:
  - <kbd>Numpad +</kbd> / <kbd>Numpad -</kbd>: Real-time smooth zooming ($50\%$ to $300\%$) without modifying window geometry.
  - <kbd>Numpad 5</kbd>: One-click zoom reset ($100\%$ centered).
  - <kbd>Numpad 4 / 6 / 8 / 2</kbd>: Interactive multi-directional video panning.

### QuickTime 7 Pro Controls & Shuttle
- **J-K-L Shuttle Navigation**:
  - <kbd>J</kbd>: Reverse / Shuttle Backward (-1x, -2x, -4x, -8x).
  - <kbd>K</kbd>: Instant Pause / Freeze Frame.
  - <kbd>L</kbd>: Shuttle Forward (+1x, +2x, +4x, +8x).
- **Movie Properties (<kbd>Ctrl + J</kbd>)**: Detailed track and container inspector (video resolution, framerate, video/audio codecs, bitrates, channels).
- **A/V Controls (<kbd>Ctrl + K</kbd>)**: Comprehensive audio equalizer and video color adjustment sliders (Brightness, Contrast, Saturation, Hue).
- **Palindrome Bounce Loop (<kbd>Ctrl + Shift + L</kbd>)**: Continuous back-and-forth bounce playback between In-point A and Out-point B.

### Interactive In-App Tutorial (<kbd>F1</kbd>)
Press <kbd>F1</kbd> at any time (or select `Help -> Tutorial & Video Trimming Guide...`) to bring up the multi-chapter interactive walkthrough dialog covering:
- Quick Start & File Playback
- Step-by-Step Video Trimming Guide
- GIF Creation & Storyboards
- Audio Extraction & Night Mode
- Video Shaders & Aspect Ratios
- Multi-Audio Tracks & Subtitle Synchronization
- Complete Keyboard Shortcuts Cheatsheet

### Windows Explorer Preview Handler & Thumbnailer
- **Preview Pane (`Alt + P`)**: Instant, smooth video previewing inside Windows File Explorer without opening any third-party app window.
- **Out-of-Process Isolation**: Runs securely inside Windows Explorer's COM surrogate (`prevhost.exe`), ensuring 100% stability.
- **High-Speed Bicubic Thumbnailer**: Automatically seeks past black intro frames to extract vibrant, sharp thumbnail previews for `.mp4`, `.mkv`, `.webm`, `.avi`, `.mov`, `.flv`, `.ts`, and `.wmv` files.

---

## Keyboard Shortcuts Cheatsheet

| Category | Shortcut | Action |
|---|---|---|
| **Playback & Transport** | <kbd>Space</kbd> | Play / Pause |
| | <kbd>Enter</kbd> / <kbd>F11</kbd> | Toggle Fullscreen Mode |
| | <kbd>Esc</kbd> | Exit Fullscreen Mode |
| | <kbd>Left</kbd> / <kbd>Right</kbd> | Seek Backward / Forward (5 seconds) |
| | <kbd>Ctrl + Left</kbd> / <kbd>Right</kbd> | Seek Backward / Forward (30 seconds) |
| | <kbd>Alt + Left</kbd> / <kbd>Right</kbd> | Seek Backward / Forward (1 minute) |
| | <kbd>.</kbd> / <kbd>,</kbd> | Step One Frame Forward / Backward |
| | <kbd>J</kbd> | QuickTime Shuttle Reverse (-1x, -2x, -4x, -8x) |
| | <kbd>K</kbd> | QuickTime Shuttle Pause / Freeze Frame |
| | <kbd>L</kbd> | QuickTime Shuttle Forward (+1x, +2x, +4x, +8x) |
| | <kbd>Home</kbd> / <kbd>End</kbd> | Jump to Beginning / End of Video |
| | <kbd>Alt + T</kbd> | Jump to Time (HH:MM:SS / MM:SS / seconds) |
| | <kbd>Ctrl + Shift + T</kbd> | Sleep Timer / After-Playback Actions |
| **Editing & Trimming** | <kbd>[</kbd> | Set In-Point A (Start Marker) |
| | <kbd>]</kbd> | Set Out-Point B (End Marker) |
| | <kbd>\</kbd> | Clear A-B Loop / Trim Markers |
| | <kbd>Ctrl + T</kbd> | RealTrimmer: Lossless Cut & Save Segment |
| | <kbd>Ctrl + G</kbd> | Export Selected Segment as Animated GIF |
| | <kbd>Ctrl + Shift + A</kbd> | Rip & Extract Audio Track |
| | <kbd>Ctrl + Shift + D</kbd> | RealDownloader: Download Web Video / Audio |
| | <kbd>Ctrl + Shift + R</kbd> | Record Current Video / Stream (Start/Stop) |
| | <kbd>Ctrl + Shift + H</kbd> | Chapter List Dialog (MKV / MP4 Chapters) |
| | <kbd>Ctrl + Shift + B</kbd> | Bookmark Manager (Persistent, Per-File) |
| | <kbd>Ctrl + Alt + B</kbd> | Add Named Bookmark / Note at Playhead |
| | <kbd>Alt + E</kbd> | Burst Capture Frames (A-B to PNGs) |
| | <kbd>Ctrl + Alt + E</kbd> | Snapshot as JPEG (quality 92) |
| **Audio Controls** | <kbd>Up</kbd> / <kbd>Down</kbd> | Volume Up / Down (5%) |
| | <kbd>M</kbd> | Mute / Unmute Audio |
| | <kbd>F3</kbd> | Open 10-Band Graphic Equalizer |
| | <kbd>Shift + N</kbd> | Toggle Night Mode Audio Normalizer |
| | <kbd>Shift + D</kbd> | Toggle PotPlayer Audio Noise Reduction (Hiss/Hum) |
| | <kbd>Shift + P</kbd> | Toggle WSOLA Pitch Preservation (Speed stays in sync) |
| | <kbd>Ctrl + Shift + Y</kbd> | Load Synced Lyrics File (.lrc) |
| | <kbd>Shift + A</kbd> | Toggle PotPlayer Voice Emphasis (Dialogue Clarity) |
| | <kbd>Shift + Y</kbd> | Toggle PotPlayer Crystality (High Treble Exciter) |
| | <kbd>Shift + E</kbd> | Cycle 10-Band Graphic Equalizer Presets |
| | <kbd>A</kbd> | Cycle Audio Streams / Tracks |
| **Video & Shaders** | <kbd>Ctrl + M</kbd> | Toggle PotPlayer Temporal Noise Reducer |
| | <kbd>Ctrl + N</kbd> | Toggle PotPlayer 3D Noise Reduction (3DNR) |
| | <kbd>Ctrl + P</kbd> | Cycle Video Shaders (Sharpen, Denoise, WarpSharp, Deblock, etc.) |
| | <kbd>Shift + B</kbd> | Cycle Sony Mobile BRAVIA Engine (BRAVIA 1, BRAVIA 2, X-Reality) |
| | <kbd>Alt + A</kbd> | Cycle Aspect Ratios (Auto, 16:9, 4:3, 21:9 Ultra-Wide) |
| | <kbd>C</kbd> | Cycle Aspect Ratios (Auto, 16:9, 4:3, 21:9 Ultra-Wide) |
| | <kbd>D</kbd> | Toggle Hardware Deinterlacing |
| | <kbd>Ctrl + J</kbd> | QuickTime Movie Properties Inspector |
| | <kbd>Ctrl + K</kbd> | QuickTime A/V Controls Dialog |
| | <kbd>Ctrl + Shift + L</kbd> | Toggle Palindrome Bounce Loop |
| **Subtitles** | <kbd>S</kbd> | Toggle Subtitles On / Off |
| | <kbd>&lt;</kbd> / <kbd>&gt;</kbd> | Subtitle Delay -0.5s / +0.5s |
| | <kbd>Ctrl + S</kbd> | Cycle Subtitle Tracks |
| **UI & Help** | <kbd>F1</kbd> | Open Interactive Tutorial & Trimming Guide |
| | <kbd>Ctrl + Shift + V</kbd> | Toggle MilkDrop-Style Fullscreen Visualizer |
| | <kbd>Ctrl + Alt + V</kbd> | Next Visualizer Preset (5 Presets) |
| | <kbd>Ctrl + Shift + U</kbd> | SHOUTcast / Icecast Radio Browser |
| | <kbd>Ctrl + Shift + S</kbd> | Online Subtitle Auto-Search (SubDB) |
| | <kbd>F9</kbd> | Cycle UI Skins (9 Themes) |
| | <kbd>Ctrl + O</kbd> | Open Media File |
| | <kbd>Ctrl + U</kbd> | Open Media URL (YouTube, HLS, HTTP) |
| | <kbd>Ctrl + F1</kbd> | Open Media Information Dialog |

---

## Versioning & Executable Filenames

StarPlayer maintains centralized semantic versioning and build numbers embedded in PE resources (`FILEVERSION` / `PRODUCTVERSION`) and executable filenames:

| File Name | Architecture | Purpose |
|---|---|---|
| `StarPlayer.exe` | Universal / x64 | Standard application entry point |
| `StarPlayer_v1.8.0_Build_20261019.exe` | x64 | Explicitly versioned standalone executable |
| `StarPlayer_v1.8.0.exe` | x64 | Semantic versioned standalone executable |
| `StarPlayer_v1.8.0_Build_20261019_x64.exe` | 64-bit | Standalone 64-bit executable |
| `StarPlayer_v1.8.0_Build_20261019_x86.exe` | 32-bit | Standalone 32-bit executable |
| `StarPlayer_v1.8.0_Build_20261019_Setup.exe` | Universal / x64 | Full graphical setup wizard (supports `/S` silent mode) |
| `StarPlayer_v1.8.0_Build_20261019_x64_Setup.exe` | 64-bit | Dedicated 64-bit setup installer |
| `StarPlayer_v1.8.0_Build_20261019_x86_Setup.exe` | 32-bit | Dedicated 32-bit setup installer |
| `StarPlayer_v1.8.0_Build_20261019_Portable.zip` | x64 & x86 | Portable archive containing both runtimes and FFmpeg DLLs |
| `StarPlayer_v1.8.0_WindowsXP_Edition.zip` | x86 (XP SP3) | Standalone portable Windows XP SP3 edition with DirectSound 8 |
| `StarPlayer_v1.8.0_XP_Setup.exe` | x86 (XP SP3) | Graphical installer dedicated for Windows XP SP3 systems |

---

## Installation & Setup

### Graphical Setup Wizard
Run `StarPlayer_v1.8.0_Build_20261019_Setup.exe` to launch the Setup Wizard:
- Customizable destination path (defaults to `%LOCALAPPDATA%\Programs\StarPlayer`).
- Automatically registers Windows Explorer Preview Handler and Thumbnails.
- Configures file associations for common media formats (`.mp4`, `.mkv`, `.avi`, `.mov`, `.webm`, etc.).
- Creates Desktop and Start Menu shortcuts.
- Generates a clean uninstaller and Windows Add/Remove Programs entry.

### Silent / Automated Deployment
For unattended enterprise or script installations, execute the installer with the `/S` flag:
```cmd
StarPlayer_v1.8.0_Build_20261019_Setup.exe /S
```

### Portable Mode
1. Extract `StarPlayer_v1.8.0_Build_20261019_Portable.zip` to any folder or USB flash drive.
2. Launch `StarPlayer_x64\StarPlayer.exe` (or `StarPlayer_v1.8.0_Build_20261019.exe`).
3. No administrative rights or registry modifications required.

### Windows Explorer Shell Extension Registration
To enable video playback directly inside the Windows File Explorer Preview Pane (`Alt + P`):
1. Right-click `register.bat` and select **Run as Administrator**.
2. Open Windows File Explorer and press <kbd>Alt + P</kbd>.
3. Click any video to view and scrub preview playback directly in the pane.
4. To unregister at any time, right-click `unregister.bat` and select **Run as Administrator**.

---

## Building From Source

### Prerequisites
- Windows 10 or 11 (64-bit or 32-bit)
- Visual Studio 2022 (MSVC v143 toolset with C++ Desktop Development)
- CMake 3.20 or newer

### Build x64 Release
```cmd
cmake -B build -S . -A x64
cmake --build build --config Release
```

### Build x86 Release
```cmd
cmake -B build32 -S . -A Win32
cmake --build build32 --config Release
```

### Packaging Release Deliverables
Run the automated packaging script to build portable archives and setup installers:
```cmd
python tools/package_release_v180.py
```

---

## Architecture & Directory Layout

```
C:\StarPlayer\
├── CMakeLists.txt              # Unified CMake build configuration (x64 & x86)
├── README.md                   # Project documentation & user manual
├── TUTORIAL.md                 # Complete feature tutorial & trimming manual
├── build.bat                   # Convenience build script
├── register.bat                # Administrator shell extension registration
├── unregister.bat              # Administrator shell extension uninstaller
├── deps/
│   ├── ffmpeg/                 # x64 FFmpeg headers, import libs, and runtime DLLs
│   ├── ffmpeg_x86/             # x86 FFmpeg headers, import libs, and runtime DLLs
│   └── yt-dlp/                 # yt-dlp executable for online stream extraction
├── dist/                       # Packaged release executables and installers
├── src/
│   ├── Version.h               # Centralized semantic version & build numbers
│   ├── StarPlayer.rc           # Windows PE VERSIONINFO resources & icons
│   ├── resource.h              # Resource identifiers
│   ├── Common.h                # Core logging, string formatting, COM helpers
│   ├── PlayerEngine.h / .cpp   # Multi-threaded FFmpeg decode pipeline & A/B looping
│   ├── VideoRenderer.h / .cpp  # Hardware Direct3D 11 video renderer & pixel shaders
│   ├── AudioRenderer.h / .cpp  # WASAPI low-latency shared-mode audio engine
│   ├── UIOverlay.h / .cpp      # 9 skin engines, brushed metal rendering, HUDs
│   ├── PreviewHandler.h / .cpp # Windows Explorer IPreviewHandler implementation
│   ├── ThumbnailProvider.h/.cpp# Windows Explorer IThumbnailProvider implementation
│   ├── App/
│   │   ├── StarPlayerApp.h/.cpp# Win32 desktop player application & accelerators
│   │   ├── PotPlayerMenu.h/.cpp# Dark-themed context menu with shortcuts
│   │   ├── TutorialDialog.h/.cpp# Interactive F1 tutorial & trimming guide
│   │   ├── MediaInfoDialog.h/.cpp# Stream & metadata properties inspector
│   │   ├── QuickControlDialog.h/.cpp# 10-band EQ and color balance dialog
│   │   └── FFmpegDownloader.h/.cpp# Stream & codec downloader helper
│   └── Installer/
│       └── StarPlayerSetup.cpp # Native Win32 Setup Wizard with /S silent support
└── tools/
    └── package_release_v180.py # Release packaging and installer generator
```

---

## License

StarPlayer is released under the **MIT License**. FFmpeg libraries are subject to LGPL v2.1+ / GPL v2+.

<!-- latest-release:start -->
## Latest release: StarPlayer v3.2.0 — JBIG2 Huffman/MMR/EXTTEMPLATE, WOFF/WOFF2/CFF2/Color Fonts, -O2 UB Fix

Released 2026-12-23. [Release notes](https://gitlab.com/ibay770/starplayer/-/releases/v3.2.0)

Downloads:
- [SHA256SUMS.txt](https://gitlab.com/-/project/89931065/uploads/7b8784b21a986d0101081b19aa4c122f/SHA256SUMS.txt)
- [StarPlayer_v3.2.0_Portable.zip](https://gitlab.com/-/project/89931065/uploads/36058f5260f1df6e2b14d98ffa8e91da/StarPlayer_v3.2.0_Portable.zip)
- [StarPlayer_v3.2.0_x86_Setup.exe](https://gitlab.com/-/project/89931065/uploads/d6b88e7867b39f6ddfa35060bf5ea881/StarPlayer_v3.2.0_x86_Setup.exe)
- [StarPlayer_v3.2.0_Setup.exe](https://gitlab.com/-/project/89931065/uploads/052000aed27a99e3179500266a349a6a/StarPlayer_v3.2.0_Setup.exe)

<!-- latest-release:end -->
