# StarPlayer v3.5.0 (Build 20261230) — Smoke Test & Verification Report

## Key New Features & Improvements in v3.5.0

1. **LosslessCut-Style Multi-Segment Split, Keep & Invert-Cut (Ad/Section Removal)**
   - **Native Zero-Reencode Cut & Split Engine (`src/App/VideoMergerDialog.h` / `.cpp`)**:
     - `ExportCutSegmentsLossless(input, segments, invertRemove, opts)`: keep selected ranges OR remove unwanted sections (`invertRemove = true`) and join the remaining parts seamlessly with chapter markers & MP4 `+faststart`.
     - `ExportSplitSegmentsLossless(input, segments, outDir, opts)` & `ExportClipsSeparateLossless(...)`: export each segment/clip to its own standalone lossless file at disk speed.
   - **In-Player Instant A–B Lossless Cut Shortcuts & Menu**:
     - `Ctrl+Shift+X` (**Lossless Cut: Export A–B Segment**): saves `[A, B]` instantly to `<stem>_cut_<MMmSSs>-<MMmSSs><ext>`.
     - `Ctrl+Alt+X` (**Lossless Cut: Remove A–B Section**): removes `[A, B]` losslessly and joins `[0, A]` + `[B, End]` to `<stem>_removed_<MMmSSs>-<MMmSSs><ext>`.
   - **Video Merger & Splitter GUI (`Ctrl+Shift+M`)**:
     - New **`Split / Dup`** toolbar button to slice/duplicate a source clip into trimmed segments in one click.
     - New **`Export Separate`** CTA button to export all queued segments as standalone lossless files.
     - Single trimmed clip lossless export enabled directly on `Merge Videos Losslessly`.
   - **Headless CLI**:
     - `StarPlayer.exe --cut-out=out.mp4 --keep=2:6 --keep=12:18 input.mp4`
     - `StarPlayer.exe --cut-out=no_ads.mp4 --remove=4:8 input.mp4`
     - `StarPlayer.exe --split-dir=out_dir --seg=0:8 --seg=8:16 input.mp4` (or `--split-every=8`)

2. **Interactive Video Peek Timeline Zoom Controls & Wheel Zoom**
   - Clickable **`−`**, **`1x`–`16x` badge**, and **`+`** pills right inside the Video Peek Filmstrip header bar (`ACTION_PEEK_ZOOM_OUT`, `ACTION_PEEK_ZOOM_RESET`, `ACTION_PEEK_ZOOM_IN`).
   - Mouse wheel directly over the Video Peek Filmstrip or Seekbar smoothly zooms the timeline window (`1x ↔ 16x`) with OSD feedback and live high-precision Video Peek tile refresh.

3. **Honest Live Active Decoder Diagnostics**
   - `CPlayerEngine::GetHWAccelName()` tracks runtime `m_hwFallbackToSw` and live `m_hwDeviceCtx`/`m_hwPixFmt`, reporting `Hardware (D3D11VA)`, `Hardware (DXVA2)`, `Software (CPU Fallback)`, or `Software (CPU)` accurately in the `Tab` Stats HUD.

## Verification Checklist
- [x] Win64 (`x86_64-w64-mingw32-g++-posix -O2 -DNDEBUG`) clean Release build & PE import audit
- [x] Win32 x86 (`i686-w64-mingw32-g++-posix -O2 -DNDEBUG`) clean Release build & PE import audit
- [x] `StarMfShimTest.exe` (x64 & x86) MF session/tee/sequencer/scrub/sink verification under Wine
- [x] `StarPlayerCodecTest.exe` (x64 & x86) verification under Wine
- [x] Win32 x86 `StarPlayer.exe` live Wine smoke test (with bundled x86 FFmpeg 8 DLLs)
- [x] Lossless `--cut-out` (`--keep` & `--remove` invert-cut), `--split-dir` (`--seg` & `--split-every`), and `--merge-out` verified with `ffprobe` + `ffmpeg -v error -f null -`
- [x] Live Wine + Xvfb UI screenshots visually verified: Video Peek Zoom (`+` / `4x` / `−`), Stats HUD (`Tab`), and Video Merger & Splitter GUI (`Split / Dup` & `Export Separate`)
- [x] Native Windows Inno Setup 6 x64 & x86 installers + Portable ZIP + `SHA256SUMS.txt` published via GitHub Actions
