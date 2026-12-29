# StarPlayer v3.4.0 (Build 20261229) — Smoke Test & Verification Report

## Key Fixes & New Features in v3.4.0

1. **Mouse & Keyboard Slider / Seeking Fixes**
   - Fixed keyframe snap-back trap in `CPlayerEngine::DecodeLoop`: seeks now honor `AVFormatContext::start_time`, clear `pb->eof_reached`/`error`, advance accurately from keyframe to target timestamp (stopping early on newer seek requests), immediately push the landed frame even while paused, and never overwrite `m_currentPositionSec` backwards to the preceding keyframe (`00:00`).
   - Expanded `CUIOverlay::OnMouseDown` hitboxes (`±8px` H / `±12px` V seekbar, `±6px` H / `±10px` V volume slider) so clicks near the slider track or thumb capture reliably instead of falling through to Play/Pause.
   - Fixed `CUIOverlay::OnMouseLeave` so active seekbar and volume slider drags are never canceled when the cursor leaves the transport bar; finalized seek/volume values in `OnMouseUp(x, y)`.
   - Fixed `WM_LBUTTONDOWN` focus acquisition (`::SetFocus(hwnd)`), selective mouse capture, and transport-bar padding click/double-click guards.
   - Fixed Loop-Zoom seek bug (passed ratio instead of seconds) and upgraded keyboard shortcuts (`Left`/`Right` `±5s`, `Shift` `±1s`, `Ctrl` `±30s`, `Ctrl+Shift` `±60s`, `Home`/`End`, `0`–`9` 0%–90%, `Up`/`Down` volume with immediate slider sync + OSD).
   - Fixed Use-After-Free in `CStarPlayerApp::OpenFile` where `BuildPlaylistFromFolder` cleared `m_playlist` while `const std::wstring& path` referenced `m_playlist[index]` (fixed `"Failed to open media"` on `NextTrack`/`PrevTrack`/EOF auto-advance).
   - Automatic software video decoder fallback when D3D11VA/DXVA2 fails on the first video packet (prevents black frames on headless/virtual GPUs and Wine).

2. **Enhanced Video Peek (Async HD Hover/Scrub Preview + Interactive Filmstrip)**
   - Non-blocking, thread-safe background Video Peek worker + 96-frame LRU cache (`GetPeekThumbnailAsync` & `GetPeekFilmstripAsync`, serialized with `m_peekLifecycleMutex` and guarded against `m_isOpening`) eliminates UI-thread freezes during seekbar hover and drag.
   - Frame-accurate thumbnail extraction up to 1200 packets / 240 frames so 5–8s GOP videos hit exact scenes in both hover cards and filmstrip tiles.
   - HD `224×126` Video Peek tooltip card shown on both hover and active scrubbing, with pointer caret, mini progress bar, tabular monospace timestamp + percentage, and chapter/bookmark badge.
   - Interactive floating **Video Peek Filmstrip** (`F4`, transport `PEEK` pill, View menu, or `--peek` CLI switch) showing 4–8 live extracted timeline frames with timestamps; click any tile to seek immediately.

3. **Professional Typography System (`StarFont`)**
   - Runtime system font probe (`src/FontSystem.h`, `src/FontSystem.cpp`) selecting `Segoe UI Variable Text/Display` → `Inter` → `Segoe UI` → `SF Pro` → `IBM Plex Sans` → `Liberation Sans`, paired with tabular monospace (`Cascadia Mono` → `JetBrains Mono` → `Consolas` → `IBM Plex Mono` → `Liberation Mono`) for timecodes, Stats HUD, and shortcut badges.
   - Rendered with `OUT_TT_PRECIS` + `CLEARTYPE_QUALITY` across transport controls, Welcome Hub, Video Peek, Stats HUD, PotPlayer context menus, Video Merger, Rename dialog, lyrics, and subtitles.

## Verification Checklist
- [x] Win64 (`x86_64-w64-mingw32-g++-posix -O2 -DNDEBUG`) clean Release build
- [x] Win32 x86 (`i686-w64-mingw32-g++-posix -O2 -DNDEBUG`) clean Release build
- [x] PE import audit: zero MinGW runtime DLLs (`libgcc_s*`, `libstdc++*`, `libwinpthread*`) and zero static `dwmapi.dll`
- [x] Live Wine + Xvfb verification on 5-second GOP multi-scene video: keyboard seek (`Right`, `3`, `6`, `Down`), mouse seekbar drag, HD `224×126` hover Video Peek card, 6-tile frame-accurate Video Peek filmstrip, and multi-file `NextTrack` (`N`) playlist switching
- [x] Lossless Video Merger (`--merge-out`) verified with `ffprobe` + `ffmpeg -f null -`
- [x] Native Windows Inno Setup 6 x64 & x86 installers + Portable ZIP + `SHA256SUMS.txt` published via GitHub Actions
