# StarPlayer v3.2.0 — 10-minute smoke test (real Windows)

For a real Windows 10/11 PC. Wine results do not count for the
Movies & TV / Photos / Paint / Explorer steps — those are exactly what
this checklist exists to prove. Work top to bottom; each step says what
"good" looks like. Stop and report at the first failure (see
"What to report back" at the end) instead of pushing on.

You need: the v3.2.0 installer (x64; use x86 only on 32-bit Windows),
one MKV file, one HEVC file, one AV1 file, one SVG, one PDF (a scanned/OCR PDF if you have one), one animated JPEG XL (.jxl) if available,
one SVG or PDF using an embedded WOFF2 or color (COLR/sbix) font if available, one JPEG
photo with EXIF (any phone photo), and ~10 minutes. Admin rights are
needed for codec registration (UAC prompts are expected).

## 1. Install (2 min)

- [ ] Run the installer. Leave the codec/integration tasks ticked
      (WIC, Media Foundation, thumbnails, Open With). Tick the
      app-local MF shim task too if offered. Leave "Star Only" unticked
      for now.
- [ ] Launch StarPlayer and play any file.

Good: installs without errors, StarPlayer opens and plays, no
"missing DLL" prompt.

## 2. Star Preferred mode + live tests (2 min)

- [ ] Open the Codec Manager (StarPlayer Tools menu →
      "System Codecs, Shell Namespace, Alias & Open With...", or run
      `StarPlayer.exe --codecs-ui`).
- [ ] Pick **Star Preferred**, press **Apply mode**, approve UAC.
- [ ] Press **Test video/audio**, then **Test pictures**.
- [ ] From a terminal in the install folder, also run:
      `StarPlayer.exe --test-mf` and `StarPlayer.exe --test-wic`

Good: both tests say StarPlayer codecs were found / passed, listing
StarPlayer decoders, encoders, per-codec families, hardware MFTs and
media sinks. The dialog's status box shows Pictures and Video/audio
`[on]`. A family marked "Not in this build" is fine if named — report
which.

## 3. Movies & TV plays MKV / HEVC / AV1 (2 min)

- [ ] Right-click the MKV → Open with → Movies & TV (or Media Player).
- [ ] Repeat with the HEVC file, then the AV1 file.

Good: each opens and plays with picture **and** sound, seeking works.
"Codec not supported" / black screen / silent playback is a failure —
note which file and which symptom. (Protected/DRM content is not
expected to work through StarPlayer and is not a failure.)

## 4. SVG/PDF thumbnails + Photos (1 min)

- [ ] In Explorer, switch the folder with the SVG and PDF to Large icons.
- [ ] Open the SVG and the PDF in Windows Photos.

Good: both show real picture thumbnails (not a generic icon), and
Photos displays them. A PDF shows its first page.

## 5. Paint save keeps EXIF (1 min)

- [ ] Open the phone JPEG in Paint, draw a dot, Save As a **new** JPEG.
- [ ] Right-click the new file → Properties → Details.

Good: camera/date/GPS details from the original are still present on
the saved copy. Empty Details = metadata was stripped = failure.

## 6. Codec Manager toggles (1 min)

- [ ] In the Codec Manager, search the codec list for `hevc`, untick
      HEVC, press **Apply ticked options** (approve UAC / reopen as
      administrator if asked, then Apply again).
- [ ] Press **List codecs**: HEVC should show as disabled. Re-tick it
      and Apply again; list shows it enabled.
- [ ] Untick **Use the graphics card**, Apply, then re-tick and Apply.
- [ ] Pick **Star Only**, Apply mode, confirm the warning. Then press
      **Restore stock**, then re-apply **Star Preferred**.

Good: every Apply finishes without FAILED lines, the list/search/filter
behaves, Movies & TV still plays the MKV after returning to Star
Preferred. Note any tick that does not survive closing and reopening
the dialog.

## 7. Shim beside an app (30 s, only if the shim task was ticked)

- [ ] Check the install folder has `mf-shim\mfplat.dll`, `mf.dll`,
      `mfreadwrite.dll`. The Codec Manager should report the shim as
      found in the mf-shim folder.
- [ ] Do **not** copy anything into `C:\Windows\System32`.

Good: all three DLLs present; dialog status agrees. (Actually running
a Windows N / WinPE app against the shim is out of scope for this
10-minute pass.)

## 8. Capture enumeration (30 s)

- [ ] If a webcam is attached, open StarPlayer's capture-device entry
      (Open menu → "Open Capture Device / Webcam / RTSP (VLC)...") and
      check the camera is enumerated/listed by name; open it briefly
      if offered.

Good: the camera appears by name. No camera attached = mark N/A, not
a failure. A camera that Windows Camera sees but StarPlayer does not
list is a failure — report both names exactly as shown.


## 8b. v3.2.0 spot checks (1 min)

- [ ] Open the scanned/OCR PDF in Photos/Explorer thumbnail: pages
      render with text (JBIG2 images, incl. Huffman/MMR-coded, no
      longer skipped). A blank page where Acrobat shows text =
      failure; note the PDF producer.
- [ ] Check the install folder contains `brotlidec.dll` and
      `LICENSE-brotli.txt` beside `StarPlayer.exe` (WOFF2 fonts need
      it; a missing-DLL prompt at launch = failure).
- [ ] If you have an SVG/PDF with an embedded WOFF2 or color font,
      open it in Photos: text renders in the real font, color glyphs
      in color. Fallback/stroke-font text or monochrome color glyphs
      = note it (not a hard failure if the file is exotic).
- [ ] Open the animated .jxl in Photos: it animates / shows frames.
      Still-only = note it (frame delays may vary).
- [ ] In StarPlayer, seek to the middle of a long file, scrub
      forward/back, and play at 2x/4x: picture follows, no hang.

Good: PDF text visible, brotlidec.dll present with no launch prompt,
WOFF2/color-font text renders or is noted, JXL animates or is noted,
scrub/rate smooth.

## 9. Uninstall / restore stock (1 min)

- [ ] Codec Manager → **Restore stock**, then **Uninstall all**
      (or uninstall StarPlayer from Windows Settings).
- [ ] Reopen Movies & TV with a plain MP4, and Explorer thumbnails
      for a JPEG.

Good: stock playback and thumbnails work as before StarPlayer;
nothing is left broken. If Star Only was ever applied, stock handlers
are back (no format that played before is now unplayable).

## What to report back

For each step: pass / fail / N/A. For any failure, include:

1. Step number and exact symptom (error text verbatim, or screenshot).
2. Windows version (`winver`) and StarPlayer version from the Codec
   Manager header; x64 or x86 installer.
3. The Codec Manager results-pane text after the failing Apply/Test
   (select all, copy), or the `--test-mf` / `--test-wic` terminal output.
4. For playback failures: file container + codecs (e.g. MKV, HEVC +
   Opus) and whether StarPlayer itself plays the same file.
5. Whether UAC was approved, and whether you were signed in as admin.

Do not report Wine results as real-Windows passes.
