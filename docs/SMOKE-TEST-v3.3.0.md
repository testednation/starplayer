# StarPlayer v3.3.0 — 10-minute smoke test (real Windows)

For a real Windows 10/11 PC. Wine results do not count for the
Movies & TV / Photos / Paint / Explorer steps — those are exactly what
this checklist exists to prove. Work top to bottom; each step says what
"good" looks like. Stop and report at the first failure (see
"What to report back" at the end) instead of pushing on.

You need: the v3.3.0 installer or portable build (x64; use x86 only on 32-bit Windows),
two or three short MP4/MKV video clips with matching codec/resolution (plus an optional mismatched clip),
one HEVC file, one AV1 file, one SVG, one PDF (a scanned/OCR PDF if you have one), one animated JPEG XL (.jxl) if available,
one JPEG photo with EXIF (any phone photo), and ~10 minutes. Admin rights are
needed for codec registration (UAC prompts are expected).

## 1. Launch, Welcome Hub & Lossless Video Merger (2 min)

- [ ] Launch StarPlayer without a file argument.
      Good: Dark title bar (Win 10/11), Welcome Hub with StarPlayer emblem and 4 quick-action cards (`Open Media`, `Merge Videos`, `Open Stream`, `Codec Manager`), clean Modern Dark transport bar (`00:00 / 00:00`) with `MERGE` and `LIST` buttons.
- [ ] Click **Merge Videos** (or press `Ctrl+Shift+M`, or run `StarPlayer.exe --merge clip1.mp4 clip2.mp4`).
- [ ] Drag-and-drop 2–3 matching video clips into the Lossless Video Merger window.
      Good: Proportional colored timeline preview updates immediately, green compatibility banner confirms stream match, clips can be reordered (Move Up/Down, Sort A-Z, Reverse) and optionally trimmed (`Trim Clip...`).
- [ ] Click **Merge Videos Losslessly**.
      Good: Completes almost instantly (zero re-encoding), embeds per-clip chapter markers, and opens the merged video in StarPlayer with smooth seeking and chapter markers on the timeline.
- [ ] Repeat with a mismatched clip (different resolution/codec) and confirm the amber compatibility warning banner clearly identifies the differing clip.
- [ ] Optional CLI check: `StarPlayer.exe --merge-out=joined.mp4 clip1.mp4 clip2.mp4` prints `MERGED OK` and exits 0.

## 2. Star Preferred mode + live tests (2 min)

- [ ] Open the Codec Manager (Welcome Hub **Codec Manager** card, Tools menu, or `StarPlayer.exe --codecs-ui`).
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
- [ ] Pick **Star Only**, Apply mode, confirm the warning. Then press
      **Restore stock**, then re-apply **Star Preferred**.

Good: every Apply finishes without FAILED lines, the list/search/filter
behaves, Movies & TV still plays the MKV after returning to Star
Preferred.

## 7. Shim beside an app (30 s, only if the shim task was ticked)

- [ ] Check the install folder has `mf-shim\mfplat.dll`, `mf.dll`,
      `mfreadwrite.dll`. The Codec Manager should report the shim as
      found in the mf-shim folder.
- [ ] Do **not** copy anything into `C:\Windows\System32`.

## 8. Uninstall / restore stock (30 s)

- [ ] Codec Manager → **Restore stock**, then **Uninstall all**
      (or uninstall StarPlayer from Windows Settings).
- [ ] Reopen Movies & TV with a plain MP4, and Explorer thumbnails
      for a JPEG.

Good: stock playback and thumbnails work as before StarPlayer;
nothing is left broken.

## What to report back

For each step: pass / fail / N/A. For any failure, include:

1. Step number and exact symptom (error text verbatim, or screenshot).
2. Windows version (`winver`) and StarPlayer version from the Codec
   Manager header; x64 or x86 build.
3. The Codec Manager results-pane text after the failing Apply/Test
   (select all, copy), or the `--test-mf` / `--test-wic` / `--merge-out=` terminal output.
4. For playback or merge failures: file container + codecs (e.g. MKV, HEVC +
   Opus) and whether StarPlayer itself plays the same file.
5. Whether UAC was approved, and whether you were signed in as admin.

Do not report Wine results as real-Windows passes.
