================================================================================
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
   • Clear Markers: Press '\' (Backslash) anytime to clear Loop Points A and B.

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
\              : Clear A-B Loop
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
