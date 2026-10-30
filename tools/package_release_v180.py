import os
import shutil
import zipfile

ROOT = r"C:\StarPlayer"
DIST = os.path.join(ROOT, "dist")
os.makedirs(DIST, exist_ok=True)

VERSION_NAME = "StarPlayer_v1.8.0_Build_20261019"
PORTABLE_DIR = os.path.join(DIST, f"{VERSION_NAME}_Portable")
PORTABLE_ZIP = os.path.join(DIST, f"{VERSION_NAME}_Portable.zip")

if os.path.exists(PORTABLE_DIR):
    shutil.rmtree(PORTABLE_DIR)
os.makedirs(PORTABLE_DIR, exist_ok=True)

x64_dest = os.path.join(PORTABLE_DIR, "StarPlayer_x64")
x86_dest = os.path.join(PORTABLE_DIR, "StarPlayer_x86")
os.makedirs(x64_dest, exist_ok=True)
os.makedirs(x86_dest, exist_ok=True)

# Copy x64 build files
b_x64 = os.path.join(ROOT, "build", "Release")
for fn in os.listdir(b_x64):
    if fn.endswith((".exe", ".dll")):
        shutil.copy2(os.path.join(b_x64, fn), os.path.join(x64_dest, fn))

# Copy x86 build files
b_x86 = os.path.join(ROOT, "build32", "Release")
for fn in os.listdir(b_x86):
    if fn.endswith((".exe", ".dll")):
        shutil.copy2(os.path.join(b_x86, fn), os.path.join(x86_dest, fn))

# Copy yt-dlp if present
yt64 = os.path.join(ROOT, "deps", "yt-dlp", "yt-dlp.exe")
if os.path.exists(yt64):
    shutil.copy2(yt64, os.path.join(x64_dest, "yt-dlp.exe"))
    shutil.copy2(yt64, os.path.join(x86_dest, "yt-dlp.exe"))

# Copy icon & documentation
ico = os.path.join(ROOT, "src", "starplayer.ico")
if os.path.exists(ico):
    shutil.copy2(ico, os.path.join(PORTABLE_DIR, "starplayer.ico"))

readme = os.path.join(ROOT, "README.md")
if os.path.exists(readme):
    shutil.copy2(readme, os.path.join(PORTABLE_DIR, "README.md"))

# Copy Sony resources
sony_src = os.path.join(ROOT, "resources", "sony")
if os.path.exists(sony_src):
    shutil.copytree(sony_src, os.path.join(PORTABLE_DIR, "resources", "sony"), dirs_exist_ok=True)

# Ensure versioned filenames exist in x64 and x86 portable folders
for dest_dir, src_exe in [(x64_dest, os.path.join(b_x64, "StarPlayer.exe")), (x86_dest, os.path.join(b_x86, "StarPlayer.exe"))]:
    if os.path.exists(src_exe):
        shutil.copy2(src_exe, os.path.join(dest_dir, f"{VERSION_NAME}.exe"))
        shutil.copy2(src_exe, os.path.join(dest_dir, "StarPlayer_v1.8.0.exe"))

# Generate comprehensive TUTORIAL.txt
tutorial_txt = """================================================================================
STARPLAYER v1.8.0 (Build 20261019)
COMPREHENSIVE FEATURE TUTORIAL, VIDEO TRIMMING GUIDE & SHORTCUTS MANUAL
================================================================================

Welcome to StarPlayer v1.8.0! StarPlayer is a lightweight, ultra-fast Windows media
player and shell preview extension engineered with native Direct3D 11 hardware
acceleration, FFmpeg decoding, and customizable retro/modern skins.

Press F1 inside the player at any time to open the in-app Tutorial Dialog!

--------------------------------------------------------------------------------
1. HOW TO TRIM VIDEOS (REALTRIMMER WALKTHROUGH)
--------------------------------------------------------------------------------
StarPlayer includes 'RealTrimmer', a high-speed lossless video trimming engine
inspired by RealPlayer. You can cut any clip in seconds with zero loss in quality!

STEP-BY-STEP TRIMMING INSTRUCTIONS:

Step 1: Set Clip Start Point (Loop Point A)
   • Play or scrub the video to where you want the trimmed clip to BEGIN.
   • Press '[' (Bracket Left) on your keyboard.
   • An on-screen display (OSD) will confirm: 'Loop Point A Set ['.

Step 2: Set Clip End Point (Loop Point B)
   • Play or scrub the video to where you want the trimmed clip to END.
   • Press ']' (Bracket Right) on your keyboard.
   • An on-screen display (OSD) will confirm: 'Loop Point B Set ] (Loop Active)'.

Step 3: Export the Trimmed Clip
   • Press 'Ctrl + T' (or right-click -> Tools -> Trim Video Clip).
   • StarPlayer extracts the segment between Point A and Point B.

Step 4: Locate Your Trimmed Clip
   • The trimmed video is saved directly in the original video's folder.
   • It is automatically named: <OriginalFileName>_trim_<start>s_<end>s.<ext>
   • Example: 'vacation_trim_12s_45s.mp4'.

SPECIAL FEATURES OF REALTRIMMER:
   • Lossless Stream Copy: Standard videos (MP4, MKV, AVI, MOV, WebM) are copied
     without re-encoding. Trimming finishes in under 1 second with 100% original quality!
   • RealMedia Remuxing: Legacy RealMedia files (.rm, .rmvb) are automatically remuxed
     to modern MP4 (H.264/AAC) format so they can play on modern devices and phones.
   • Quick 30s Snip: If no A-B markers are set, pressing Ctrl+T automatically trims
     a 30-second highlight clip centered around your current playback position!
   • Clear Markers: Press '\\' (Backslash) anytime to clear Loop Points A and B.

--------------------------------------------------------------------------------
2. ANIMATED GIF & STORYBOARD CONTACT SHEETS
--------------------------------------------------------------------------------
• Export Animated GIF (Ctrl + Shift + G):
  Creates a smooth, looping animated GIF clip directly from the video with custom
  high-quality palette generation. Perfect for Discord, Slack, and social sharing.

• 4x4 Storyboard Contact Sheet (Ctrl + G):
  Generates a 16-frame 4x4 contact sheet overview of the entire video with timestamps
  and technical media parameters.

• Capture Snapshot Frame (Ctrl + S):
  Captures the exact pristine video frame at full native resolution, saves as PNG,
  and automatically copies it to the Windows Clipboard for instant pasting.

--------------------------------------------------------------------------------
3. AUDIO TOOLS: RIPPER, EQUALIZER & NIGHT MODE
--------------------------------------------------------------------------------
• Audio Ripper (Ctrl + Shift + A):
  Extract high-quality MP3 (192 kbps) or lossless audio directly from any video.

• 10-Band Graphic Equalizer (Shift + E):
  Cycle through 7 tuned presets: Flat, Rock, Pop, Bass Boost, Vocal, Cinema, Techno.

• Audio Normalizer / Night Mode (Shift + N):
  Compresses extreme dynamic ranges in real time—amplifies whisper dialogue while
  dampening loud explosions for comfortable late-night viewing.

• Audio / Video Sync Correction:
  Shift + Z (Advance +50ms), Shift + X (Delay -50ms), Shift + C (Reset 0ms).

--------------------------------------------------------------------------------
4. VIDEO ENHANCEMENTS: SHADERS, FILTERS & ASPECT RATIO
--------------------------------------------------------------------------------
• Hardware Acceleration (H):
  Toggle between Software (CPU), D3D11VA, and DXVA2 hardware video decoders.

• Aspect Ratio Overrides (Shift + A):
  Cycle between Original (Auto), 16:9 Widescreen, 4:3 Standard TV, 21:9 UltraWide,
  and Fill / Stretch to Window.

• Cinematic Color Filters (C):
  Normal, Teal & Orange (Cinematic), Vintage Warm, Technicolor 3-Strip, Film Noir.

• Pixel Shaders (Ctrl + P) & Sony Mobile BRAVIA Engine (Shift + B):
  Sony Mobile BRAVIA Engine (Live Colour + S-curve contrast),
  Sony Mobile BRAVIA Engine 2 (Adaptive Tonecurve + deep black expander),
  Sony X-Reality for Mobile (Super-Resolution multi-band detail synthesis),
  PotPlayer Sharpen, Denoise, Night Vision (Scanlines), Invert, Emboss,
  KMPlayer Full Range Remap (16-235), and Cartoon Contour.

• Video Rotation & Mirroring:
  Alt + R (Rotate 90°), Ctrl + F (Mirror Horizontal), U (Reset Colors to 100%).

--------------------------------------------------------------------------------
5. SUBTITLES & MULTI-AUDIO MANAGEMENT
--------------------------------------------------------------------------------
• Load External Subtitles (Ctrl + L): Supports .srt, .ass, .ssa, .vtt, .sub.
• Show / Hide Subtitles (V): Toggle subtitles on/off.
• Cycle Subtitle Stream (Shift + V): Switch between embedded languages.
• Subtitle Color (Alt + V): White, Cinema Yellow, Cyan Blue.
• Subtitle Size & Position:
  Alt + PageUp / Alt + PageDown (Font Size ±2pt).
  Alt + Up / Alt + Down (Vertical Position ±10px).
• Subtitle Sync: Shift + > (Advance +0.5s), Shift + < (Delay -0.5s).
• Multi-Audio Streams (A): Switch between audio languages or commentary.

--------------------------------------------------------------------------------
6. COMPLETE KEYBOARD SHORTCUTS TABLE
--------------------------------------------------------------------------------
[PLAYBACK & NAVIGATION]
Space          : Play / Pause
X              : Stop
Enter / F11    : Toggle Fullscreen
Shift + F      : Cycle Next Display Fullscreen
Left / Right   : Seek -5s / +5s (Shift+Ctrl: -10s / +30s)
. / ,          : Step Next Frame / Prev Frame
PageDown / Up  : Jump Next Marker / Prev Marker
Shift+[ / ]    : Speed -0.25x / Speed +0.25x (0.5x to 2.0x)
Backspace      : Reset Speed (1.0x)
B / N          : Previous Track / Next Track

[VIDEO TRIMMING & A-B LOOP]
[              : Set Loop Point A (Trim Start)
]              : Set Loop Point B (Trim End)
\\              : Clear A-B Loop
Ctrl + T       : Trim Video Clip (RealTrimmer)

[AUDIO & EQUALIZER]
M              : Mute / Unmute Audio
Up / Down      : Volume Up / Volume Down (5%)
Shift + N      : Toggle Audio Normalizer (Night Mode)
Shift + E      : Cycle Equalizer Presets
A              : Cycle Audio Streams / Languages
Shift + Z / X  : Audio Sync Advance (+50ms) / Delay (-50ms)
Shift + C      : Reset Audio Sync (0ms)
Ctrl+Shift+A   : Audio Ripper (Rip to MP3)
Ctrl + V       : Toggle Live 16-Band Audio FFT Spectrum Analyzer

[SUBTITLES]
Ctrl + L       : Load External Subtitle File
V              : Toggle Subtitles On / Off
Shift + V      : Cycle Embedded Subtitle Stream
Alt + V        : Cycle Subtitle Color (White, Yellow, Cyan)
Alt + PgUp/Dn  : Subtitle Size (+2pt / -2pt)
Alt + Up/Down  : Subtitle Position (+10px / -10px)
Shift + > / <  : Subtitle Sync (+0.5s / -0.5s)

[VIDEO & SHADERS]
Shift + A      : Cycle Aspect Ratio (Auto, 16:9, 4:3, 21:9, Stretch)
H              : Cycle Hardware Acceleration (CPU, D3D11VA, DXVA2)
C              : Cycle Color Filters (Teal & Orange, Vintage, Noir, etc.)
Shift + B      : Cycle Sony Mobile BRAVIA Engine (MBE 1, MBE 2, X-Reality, Off)
Ctrl + P       : Cycle Pixel Shaders (Bravia, Sharpen, Denoise, Scanlines, etc.)
Alt + R        : Rotate 90 Degrees
Ctrl + F       : Mirror Horizontally (Flip)
U              : Reset Colors (100%)
W / Q          : Brightness (+5 / -5)
R / E          : Contrast (+5% / -5%)
Y              : Saturation (+5%)

[TOOLS & INTERFACE]
F1             : Feature Tutorial & Video Trimming Guide
Ctrl + F1 / I  : MediaInfo Technical Inspector
F5 / Alt + G   : Quick Control Center / Box
Ctrl + G       : Storyboard Contact Sheet (4x4)
Ctrl+Shift+G   : Export Animated GIF Clip
Ctrl + E       : Capture Snapshot Frame to File
Ctrl + C       : Copy Current Frame Image to Clipboard
T              : Toggle Always On Top
Ctrl + M       : Toggle Mini-Player (Picture-in-Picture)
F6 / Ctrl + L  : Toggle Playlist Drawer
Tab            : Toggle Stats HUD Overlay
K              : Cycle Player Skin (10 Iconic Skins, incl. Sony Xperia Album)
Ctrl + H       : Minimize to System Tray
Alt + F4       : Exit StarPlayer
"""

with open(os.path.join(PORTABLE_DIR, "TUTORIAL.txt"), "w", encoding="utf-8") as f:
    f.write(tutorial_txt)

with open(os.path.join(ROOT, "TUTORIAL.md"), "w", encoding="utf-8") as f:
    f.write(tutorial_txt)

# Batch launcher
bat_launcher = """@echo off
setlocal
cd /d "%~dp0"
if "%PROCESSOR_ARCHITECTURE%"=="AMD64" (
    start "" "%~dp0StarPlayer_x64\\StarPlayer.exe" %*
) else if "%PROCESSOR_ARCHITEW6432%"=="AMD64" (
    start "" "%~dp0StarPlayer_x64\\StarPlayer.exe" %*
) else (
    start "" "%~dp0StarPlayer_x86\\StarPlayer.exe" %*
)
"""
with open(os.path.join(PORTABLE_DIR, "StarPlayer.bat"), "w", encoding="utf-8") as f:
    f.write(bat_launcher)

# Registration scripts
reg_x64 = """@echo off
cd /d "%~dp0"
echo Registering StarPlayer 64-bit Explorer Media Preview Handler...
regsvr32.exe "%~dp0StarPlayer_x64\\StarPlayerShellExt.dll"
echo Done.
pause
"""
with open(os.path.join(PORTABLE_DIR, "Register_ShellExt_x64.bat"), "w", encoding="utf-8") as f:
    f.write(reg_x64)

reg_x86 = """@echo off
cd /d "%~dp0"
echo Registering StarPlayer 32-bit Explorer Media Preview Handler...
regsvr32.exe "%~dp0StarPlayer_x86\\StarPlayerShellExt.dll"
echo Done.
pause
"""
with open(os.path.join(PORTABLE_DIR, "Register_ShellExt_x86.bat"), "w", encoding="utf-8") as f:
    f.write(reg_x86)

unreg = """@echo off
cd /d "%~dp0"
echo Unregistering StarPlayer Explorer Shell Extension...
regsvr32.exe /u "%~dp0StarPlayer_x64\\StarPlayerShellExt.dll" 2>nul
regsvr32.exe /u "%~dp0StarPlayer_x86\\StarPlayerShellExt.dll" 2>nul
echo Done.
pause
"""
with open(os.path.join(PORTABLE_DIR, "Unregister_ShellExt.bat"), "w", encoding="utf-8") as f:
    f.write(unreg)

# Copy StarPlayerSetup installer into portable root as well
shutil.copy2(os.path.join(b_x64, "StarPlayerSetup.exe"), os.path.join(PORTABLE_DIR, "StarPlayerSetup.exe"))

# Create Portable Zip
if os.path.exists(PORTABLE_ZIP):
    os.remove(PORTABLE_ZIP)

with zipfile.ZipFile(PORTABLE_ZIP, 'w', zipfile.ZIP_DEFLATED) as zf:
    for root, dirs, files in os.walk(PORTABLE_DIR):
        for f in files:
            full_path = os.path.join(root, f)
            rel_path = os.path.relpath(full_path, DIST)
            zf.write(full_path, rel_path)

print(f"Created Portable Archive: {PORTABLE_ZIP} ({os.path.getsize(PORTABLE_ZIP):,} bytes)")

# Create Dedicated Installers with version and build number in filename
setup_universal = os.path.join(DIST, f"{VERSION_NAME}_Setup.exe")
setup_x64 = os.path.join(DIST, f"{VERSION_NAME}_x64_Setup.exe")
setup_x86 = os.path.join(DIST, f"{VERSION_NAME}_x86_Setup.exe")

shutil.copy2(os.path.join(b_x64, "StarPlayerSetup.exe"), setup_universal)
shutil.copy2(os.path.join(b_x64, "StarPlayerSetup.exe"), setup_x64)
shutil.copy2(os.path.join(b_x86, "StarPlayerSetup.exe"), setup_x86)

print(f"Created Setup Installer: {setup_universal} ({os.path.getsize(setup_universal):,} bytes)")
print(f"Created x64 Setup: {setup_x64} ({os.path.getsize(setup_x64):,} bytes)")
print(f"Created x86 Setup: {setup_x86} ({os.path.getsize(setup_x86):,} bytes)")

# Create Standalone Executables with version and build number in filename
player_universal = os.path.join(DIST, f"{VERSION_NAME}.exe")
player_x64 = os.path.join(DIST, f"{VERSION_NAME}_x64.exe")
player_x86 = os.path.join(DIST, f"{VERSION_NAME}_x86.exe")

shutil.copy2(os.path.join(b_x64, "StarPlayer.exe"), player_universal)
shutil.copy2(os.path.join(b_x64, "StarPlayer.exe"), player_x64)
shutil.copy2(os.path.join(b_x86, "StarPlayer.exe"), player_x86)

print(f"Created Standalone Executable: {player_universal} ({os.path.getsize(player_universal):,} bytes)")
print(f"Created x64 Executable: {player_x64} ({os.path.getsize(player_x64):,} bytes)")
print(f"Created x86 Executable: {player_x86} ({os.path.getsize(player_x86):,} bytes)")
print("ALL RELEASE PACKAGES AND INSTALLERS CREATED SUCCESSFULLY!")
