#include "TutorialDialog.h"
#include "../resource.h"
#include "../Version.h"
#include <commctrl.h>
#include <shellapi.h>
#include <vector>
#include <algorithm>

static const wchar_t* SZ_TUTORIAL_CLASS = L"StarPlayerTutorialClass";

struct TutorialTopic {
    const wchar_t* title;
    const wchar_t* content;
};

static const std::vector<TutorialTopic>& GetTutorialTopics() {
    static const std::vector<TutorialTopic> s_topics = {
        {
            L"🎬 1. Quick Start Guide",
            L"=========================================================================\r\n"
            L"STARPLAYER v2.6.0 — QUICK START GUIDE\r\n"
            L"=========================================================================\r\n\r\n"
            L"Welcome to StarPlayer! StarPlayer is a lightweight, ultra-fast Windows media\r\n"
            L"player and shell preview extension engineered with native Direct3D 11 hardware\r\n"
            L"acceleration, FFmpeg decoding, LosslessCut timeline zoom, and customizable skins.\r\n\r\n"
            L"1. OPENING FILES & STREAMS:\r\n"
            L"   • Drag & Drop: Simply drag any audio or video file directly into StarPlayer.\r\n"
            L"   • Open File: Press Ctrl + O to browse your local drives.\r\n"
            L"   • Open Stream: Press Ctrl + U to stream YouTube, Twitch, HLS, or direct HTTP/HTTPS URLs.\r\n"
            L"   • Windows Explorer: Right-click any video in Windows and choose 'Play with StarPlayer'.\r\n\r\n"
            L"2. BASIC PLAYBACK CONTROLS:\r\n"
            L"   • Spacebar          : Play / Pause\r\n"
            L"   • X                 : Stop and rewind to beginning\r\n"
            L"   • Left / Right      : Seek -5s / +5s (Shift+Ctrl+Arrow for -10s / +30s)\r\n"
            L"   • Mouse Scroll Wheel: Smooth volume up / down (or Up/Down arrows)\r\n"
            L"   • M                 : Mute / Unmute audio\r\n"
            L"   • Enter (or F11)    : Toggle Fullscreen mode\r\n"
            L"   • Shift + F         : Cycle Fullscreen across multiple monitors\r\n"
            L"   • Ctrl + M          : Toggle Mini-Player (floating Picture-in-Picture)\r\n"
            L"   • Ctrl + Alt + T    : Show / Hide In-Taskbar Player Bar (@MAX Tray Player mode, drag grip to reposition)\r\n"
            L"   • Ctrl + Alt + J    : JPLAY Audiophile Engine Panel (ULTRAstream, WASAPI Exclusive, DAC Link, Bit-Perfect, RAM)\r\n"
            L"   • Ctrl + Alt + H    : JPLAY Hibernate Mode (Zero-Noise Audiophile Listening — press ESC/click to wake)\r\n"
            L"   • Ctrl + Alt + S    : SVP SmoothVideo Project Panel (60/120/144 fps Optical Flow MEMC, Profiles, Black Bars, SVPcode)\r\n"
            L"   • Alt + M           : SVP Demo Mode Split-Screen (Original | SVP Real-Time Optical Flow comparison)\r\n"
            L"   • Alt + O           : Cycle SVPlight Outer / Ambient Lighting (Off / Fill Black Bars / 4-Side Glow)\r\n"
            L"   • Ctrl + Alt + P    : CyberLink PowerDVD TrueTheater Suite (HDR, Color, CLEV Lighting, HD, Audio Acoustics, Split Demo)\r\n"
            L"   • Ctrl + Alt + C    : PowerDVD TV / 10-Foot Cinema Mode (Fullscreen + Big Living-Room UI)\r\n"
            L"   • Alt + Backspace   : PowerDVD Say-It-Again (-6s Jump + Temporary Dialogue Clarifier & Subtitles Boost)\r\n"
            L"   • Ctrl + Shift + E  : VLC Effects, Geometry, Hue/Gamma, Crop, 360° VR Viewer, Marquee & Track Sync\r\n"
            L"   • Alt + C           : VLC Cycle Interactive Video Crop Preset (16:9 / 16:10 / 4:3 / 2.35:1 / 2.39:1 / 1:1)\r\n"
            L"   • Ctrl + Alt + L    : VLC Messages & Registered Media Foundation (MFT) / WIC Codec Inspector\r\n"
            L"   • Ctrl + B          : WinDVD Boss Key (Instant panic hide & mute, global Ctrl+B to restore)\r\n"
            L"   • Shift + D         : CyberLink Dialogue Clarifier (speech frequency isolation boost)\r\n"
            L"   • Shift + S         : CyberLink Headphone 3D Virtual Surround (CLHP spatial audio)\r\n"
            L"   • Alt + D           : Dolby 3D Spatial Sound (Cinema 7.1 / Binaural Atmos / Concert Hall)\r\n"
            L"   • Alt + U           : Audio Artifact Smoother / De-Clicker (anti-jitter & pop removal)\r\n"
            L"   • Alt + S           : Stabilize Shaky Footage (Real-Time EIS Handheld / Tripod)\r\n"
            L"   • Shift + T         : CyberLink TrueTheater Lighting (CLEV dynamic shadow & contrast lift)\r\n"
            L"   • Shift + G         : Sonic CinePlayer 35mm Celluloid Film Grain simulation\r\n"
            L"   • F6 (or Ctrl + L)  : Toggle Playlist drawer\r\n"
            L"   • Tab               : Toggle Stats HUD overlay (codecs, bitrate, spectrum)\r\n"
            L"   • K                 : Cycle through 12 iconic skins (Sony Xperia, PowerDVD, CinePlayer, QuickTime, PotPlayer, Winamp, VLC, etc.)\r\n"
            L"   • Ctrl + H          : Minimize to System Tray for background audio playback\r\n"
        },
        {
            L"✂️ 2. How to Trim Videos (RealTrimmer)",
            L"=========================================================================\r\n"
            L"HOW TO TRIM VIDEOS (REALTRIMMER & TIMELINE ZOOM WALKTHROUGH)\r\n"
            L"=========================================================================\r\n\r\n"
            L"StarPlayer includes 'RealTrimmer', a high-speed lossless video trimming engine\r\n"
            L"inspired by RealPlayer and LosslessCut. You can cut any clip in seconds with\r\n"
            L"zero loss in quality and sub-frame timeline magnification!\r\n\r\n"
            L"STEP-BY-STEP TRIMMING INSTRUCTIONS:\r\n\r\n"
            L"Step 1: Set Clip Start Point (Loop Point A)\r\n"
            L"   • Play or scrub the video to where you want the trimmed clip to BEGIN.\r\n"
            L"   • Press '[' (Bracket Left) on your keyboard.\r\n"
            L"   • TIP: Press 'Ctrl + [' to set Point A AND immediately zoom into Point A (8x zoom)!\r\n"
            L"   • An on-screen display (OSD) will confirm: 'Loop Point A Set ['.\r\n\r\n"
            L"Step 2: Zoom & Micro-Scrub to Precise Cut Frame\r\n"
            L"   • Press 'Z' on your keyboard to toggle LosslessCut 8x comfortable timeline zoom.\r\n"
            L"   • Hold 'Ctrl' and roll your Mouse Wheel over the seekbar to zoom dynamically (1x to 128x).\r\n"
            L"   • Press 'Ctrl + Up' / 'Ctrl + Down' or 'Ctrl + +' / 'Ctrl + -' to adjust zoom level.\r\n"
            L"   • Use '.' and ',' to step forward and backward frame-by-frame for 100% precision.\r\n\r\n"
            L"Step 3: Set Clip End Point (Loop Point B)\r\n"
            L"   • Scrub the video to where you want the trimmed clip to END.\r\n"
            L"   • Press ']' (Bracket Right) on your keyboard (or 'Ctrl + ]' to set & zoom in).\r\n"
            L"   • An on-screen display (OSD) will confirm: 'Loop Point B Set ] (Loop Active)'.\r\n\r\n"
            L"Step 4: Zoom to Trim Selection\r\n"
            L"   • Press 'Ctrl + Z' (or Alt + Z) anytime to automatically scale the timeline\r\n"
            L"     so your exact trim range (Point A to Point B) fills the seekbar!\r\n\r\n"
            L"Step 5: Export the Trimmed Clip\r\n"
            L"   • Press 'Ctrl + T' (or right-click -> Tools -> Trim Video Clip).\r\n"
            L"   • StarPlayer extracts the segment between Point A and Point B losslessly.\r\n\r\n"
            L"Step 6: Locate Your Trimmed Clip\r\n"
            L"   • The trimmed video is saved directly in the original video's folder.\r\n"
            L"   • It is automatically named: <OriginalFileName>_trim_<start>s_<end>s.<ext>\r\n"
            L"   • Example: 'vacation_trim_12s_45s.mp4'.\r\n\r\n"
            L"SPECIAL FEATURES OF REALTRIMMER:\r\n"
            L"   • Lossless Stream Copy: Standard videos (MP4, MKV, AVI, MOV, WebM) are copied\r\n"
            L"     without re-encoding. Trimming finishes in under 1 second with 100% original quality!\r\n"
            L"   • RealMedia Remuxing: Legacy RealMedia files (.rm, .rmvb) are automatically remuxed\r\n"
            L"     to modern MP4 (H.264/AAC) format so they can play on modern devices and phones.\r\n"
            L"   • Quick 30s Snip: If no A-B markers are set, pressing Ctrl+T automatically trims\r\n"
            L"     a 30-second highlight clip centered around your current playback position!\r\n"
            L"   • Clear Markers: Press '\\' (Backslash) anytime to clear Loop Points A and B.\r\n"
            L"     Press 'Ctrl + \\' to clear markers AND reset timeline zoom back to 1x.\r\n"
        },
        {
            L"🎨 3. Animated GIF & Real-Time Storyboard",
            L"=========================================================================\r\n"
            L"ANIMATED GIF, REAL-TIME STORYBOARDS & SNAPSHOTS\r\n"
            L"=========================================================================\r\n\r\n"
            L"1. REAL-TIME INTERACTIVE STORYBOARD VIEWER (Ctrl + G):\r\n"
            L"   • Displays an interactive 4x4 contact matrix of 16 scene thumbnails.\r\n"
            L"   • Real-Time Jumping: Click ANY thumbnail in the grid to immediately seek\r\n"
            L"     the video to that exact scene timestamp!\r\n"
            L"   • Hover over any scene to see its full timecode and thumbnail highlight.\r\n"
            L"   • Save Contact Sheet: Click 'Save PNG Image' to export the contact sheet.\r\n"
            L"   • Clipboard Export: Click 'Copy to Clipboard' (or Ctrl+C) to paste instantly.\r\n\r\n"
            L"2. EXPORT ANIMATED GIF CLIP (Ctrl + Shift + G):\r\n"
            L"   • Creates a smooth, looping animated GIF clip directly from the video.\r\n"
            L"   • Uses custom color palette generation for vibrant, artifact-free GIFs.\r\n"
            L"   • Perfect for sharing short scenes on Discord, Slack, forums, and social media.\r\n\r\n"
            L"3. PRISTINE FRAME SNAPSHOT (Ctrl + S or Ctrl + E):\r\n"
            L"   • Captures the exact pristine video frame at full native resolution.\r\n"
            L"   • Saves the screenshot as a PNG file in the video's directory.\r\n"
            L"   • Automatically copies the image to the Windows Clipboard for instant pasting!\r\n"
        },
        {
            L"🎵 4. Audio Ripper, Equalizer & Night Mode",
            L"=========================================================================\r\n"
            L"AUDIO TOOLS & ENHANCEMENTS\r\n"
            L"=========================================================================\r\n\r\n"
            L"1. AUDIO RIPPER (Ctrl + Shift + A):\r\n"
            L"   • Extract the complete audio soundtrack from any video or music file.\r\n"
            L"   • Choose between High Quality MP3 (192 kbps) or Lossless Audio Copy.\r\n"
            L"   • Custom save location dialog lets you name and save the extracted music.\r\n\r\n"
            L"2. 10-BAND GRAPHIC EQUALIZER (Shift + E):\r\n"
            L"   • Built-in real-time audio equalization with 7 tailored presets:\r\n"
            L"     - Flat: Unaltered studio reference curve.\r\n"
            L"     - Rock: Boosted low bass and high treble.\r\n"
            L"     - Pop: Smooth midrange vocal enhancement.\r\n"
            L"     - Bass Boost: Powerful sub-bass punch for EDM & action scenes.\r\n"
            L"     - Vocal: Crystal clear dialogue clarity.\r\n"
            L"     - Cinema: Wide dynamic soundstage for home theater.\r\n"
            L"     - Techno: Aggressive punchy electronic sound.\r\n\r\n"
            L"3. AUDIO NORMALIZER / NIGHT MODE (Shift + N):\r\n"
            L"   • Automatically compresses extreme dynamic ranges in real time.\r\n"
            L"   • Amplifies whisper-quiet dialogue while dampening loud explosions.\r\n"
            L"   • Enjoy late-night movie watching without constantly adjusting volume!\r\n\r\n"
            L"4. CYBERLINK DIALOGUE CLARIFIER (Shift + D):\r\n"
            L"   • 1.8 kHz speech formant isolation with +6.5 dB parametric band lift.\r\n"
            L"   • Separates actors' voices from loud musical scores and background noise.\r\n\r\n"
            L"5. CYBERLINK HEADPHONE VIRTUAL SURROUND / CLHP (Shift + S):\r\n"
            L"   • Binaural spatial acoustic modeling over standard stereo headphones.\r\n"
            L"   • Interaural time delay (0.28ms) + head shadow crossfeed creates a wide out-of-head 3D soundstage.\r\n\r\n"
            L"6. DOLBY 3D SPATIAL SOUND (Alt + D):\r\n"
            L"   • Cycles between Off, Dolby 3D Cinema (Virtual 7.1 Theater), Dolby 3D Headphone (Binaural Atmos),\r\n"
            L"     and Dolby 3D Concert Hall with LFE bass warmth, matrix surround extraction, and prime early reflections.\r\n\r\n"
            L"7. AUDIO ARTIFACT SMOOTHER & DE-CLICKER (Alt + U, ON by default):\r\n"
            L"   • Smooths jerky audio, digital clicks/pops, DC thumps, and packet-underrun glitches in real time\r\n"
            L"     with zero-allocation ring buffering, smooth cosine fade-ins, and soft-knee tanh limiting.\r\n\r\n"
            L"8. AUDIO / VIDEO SYNC CORRECTION:\r\n"
            L"   • Shift + Z : Advance audio by +50 milliseconds.\r\n"
            L"   • Shift + X : Delay audio by -50 milliseconds.\r\n"
            L"   • Shift + C : Reset audio sync back to 0ms.\r\n"
        },
        {
            L"📺 5. Video Shaders, Sony BRAVIA & Filters",
            L"=========================================================================\r\n"
            L"VIDEO TRANSFORMATIONS & POST-PROCESSING\r\n"
            L"=========================================================================\r\n\r\n"
            L"1. POTPLAYER VIDEO NOISE REDUCTION & CLARITY:\r\n"
            L"   • Temporal Noise Reducer (Ctrl + M): Dynamic inter-frame averaging eliminates grain.\r\n"
            L"   • 3DNR Noise Reduction (Ctrl + N): Spatial bilateral + temporal 3D filtering.\r\n"
            L"   • WarpSharp Edge Clarity: Contour gradient sharpening without flat noise amplification.\r\n"
            L"   • Adaptive Deblocking: Removes 8x8 MPEG/H.264 macroblock boundary compression artifacts.\r\n\r\n"
            L"2. KMPLAYER DEINTERLACING:\r\n"
            L"   • Motion-Adaptive Deinterlacing (Ctrl + D):\r\n"
            L"     - Off: Native progressive pass-through.\r\n"
            L"     - Field Blend: Blends odd/even lines to eliminate interlacing combs.\r\n"
            L"     - Bob (Line Doubler): Reconstructs missing fields via adjacent scanline interpolation.\r\n"
            L"     - Linear Adaptive: Directional gradient interpolation along slanted edges.\r\n\r\n"
            L"3. LOSSLESSCUT TIMELINE ZOOM & CANVAS ZOOM:\r\n"
            L"   • Timeline Zoom Shortcuts:\r\n"
            L"     - Z                 : Toggle comfortable 8x Timeline Zoom on the seekbar.\r\n"
            L"     - Ctrl + Z / Alt + Z: Zoom Timeline to fit current Trim Selection (A-B Range).\r\n"
            L"     - Ctrl + Up / Down  : Zoom In / Out Timeline scale (1x up to 128x).\r\n"
            L"     - Ctrl + + / -      : Zoom In / Out Timeline scale.\r\n"
            L"     - Ctrl + Wheel      : Zoom Timeline (over seekbar) or Video Canvas (over video).\r\n"
            L"     - Shift + Wheel     : Zoom Timeline In / Out anywhere.\r\n"
            L"   • Canvas Zoom & Pan Shortcuts:\r\n"
            L"     - + / - (or Num +/-): Zoom Video Canvas In / Out (25% up to 1000%).\r\n"
            L"     - 0 / Ctrl + 0      : Reset Video Zoom & Timeline Zoom back to 100% / 1x.\r\n"
            L"     - Mouse Drag        : Left-drag or Middle-drag to pan zoomed video canvas.\r\n"
            L"     - Num 4 / 6 / 8 / 2 : Pan video frame Left, Right, Up, and Down.\r\n\r\n"
            L"4. SONY MOBILE BRAVIA ENGINE & X-REALITY (Shift + B):\r\n"
            L"   • Ported directly from the Sony Xperia Album processing architecture:\r\n"
            L"     - Sony Mobile BRAVIA Engine 1: Contrast enhancement S-Curve + Live Colour.\r\n"
            L"     - Sony Mobile BRAVIA Engine 2: Adaptive tone curve, dynamic black level,\r\n"
            L"       edge sharpness & Triluminos display color gamut expansion.\r\n"
            L"     - Sony X-Reality for Mobile: Intelligent noise reduction, micro-texture\r\n"
            L"       reconstruction and super-resolution edge crisping.\r\n"
            L"   • Click the 'BRAVIA' pill badge on the Sony Xperia skin to cycle engines!\r\n\r\n"
            L"5. ASPECT RATIO OVERRIDES (Alt + A):\r\n"
            L"   • Cycle through framing formats on the fly:\r\n"
            L"     - Original (Auto): Native container aspect ratio.\r\n"
            L"     - 16:9 Widescreen: Standard HDTV & 4K monitor framing.\r\n"
            L"     - 4:3 Standard TV: Retro CRT format for classic TV series & anime.\r\n"
            L"     - 21:9 UltraWide: Anamorphic cinema presentation.\r\n"
            L"     - CinemaScope 2.35:1: Classic Panavision cinematic letterbox matte.\r\n"
            L"     - CinemaScope 2.40:1: Modern theatrical anamorphic widescreen matte.\r\n"
            L"     - TrueTheater Stretch: CyberLink smart panoramic stretch (undistorted central 50%, gradual non-linear edge stretch).\r\n"
            L"     - Fill / Stretch: Fills the entire window with zero black bars.\r\n\r\n"
            L"6. COLOR FILTER PRESETS (C):\r\n"
            L"   • Normal: Neutral true-to-source colors.\r\n"
            L"   • Teal & Orange: Modern Hollywood cinematic blockbuster color grade.\r\n"
            L"   • Vintage Warm: Golden nostalgic tone with softened highlights.\r\n"
            L"   • Technicolor: Hyper-saturated 3-strip vintage film look.\r\n"
            L"   • Film Noir: Classic high-contrast black and white.\r\n\r\n"
            L"7. PIXEL SHADERS (Ctrl + P):\r\n"
            L"   • CyberLink TrueTheater Lighting / CLEV (Shift + T): Dynamic shadow detail lift and luma S-curve contrast boost.\r\n"
            L"   • Sonic CinePlayer 35mm Film Grain (Shift + G): Dynamic celluloid grain simulation to eliminate 8-bit banding.\r\n"
            L"   • PotPlayer Sharpen: 3x3 convolution edge enhancement.\r\n"
            L"   • PotPlayer Denoise: Smooth Gaussian blur noise reduction.\r\n"
            L"   • PotPlayer Night Vision: CRT green phosphor scanline simulation.\r\n"
            L"   • PotPlayer Invert Colors: Negative film mode.\r\n"
            L"   • PotPlayer Emboss: 3D relief texture filter.\r\n"
            L"   • KMPlayer Remap 16-235: Expands limited TV color range to full 0-255 RGB.\r\n"
            L"   • KMPlayer Contour: Cel-shaded cartoon outline effect.\r\n\r\n"
            L"8. ROTATION & MIRRORING:\r\n"
            L"   • Alt + R : Rotate video 90 degrees clockwise.\r\n"
            L"   • Ctrl + F : Flip video horizontally (mirror mode).\r\n"
            L"   • U : Reset brightness, contrast, and saturation adjustments.\r\n"
        },
        {
            L"💬 6. Subtitles & Multi-Audio Streams",
            L"=========================================================================\r\n"
            L"SUBTITLES & MULTI-AUDIO MANAGEMENT\r\n"
            L"=========================================================================\r\n\r\n"
            L"1. SUBTITLE FILE SUPPORT:\r\n"
            L"   • Load File: Drag and drop any .srt, .ass, .ssa, .vtt, or .sub file.\r\n"
            L"   • Auto-Load: External subtitles with matching filenames load automatically.\r\n"
            L"   • Show / Hide: Press 'V' to toggle subtitles on and off.\r\n\r\n"
            L"2. MULTI-STREAM CYCLING (Shift + V):\r\n"
            L"   • For MKV and MP4 files with multiple embedded subtitle languages, press\r\n"
            L"     Shift + V to cycle through each available stream.\r\n\r\n"
            L"3. SUBTITLE COLOR CUSTOMIZATION (Alt + V):\r\n"
            L"   • Crisp White: Standard modern aesthetic.\r\n"
            L"   • Cinema Yellow: High-contrast theater style.\r\n"
            L"   • Cyan Blue: Sci-Fi neon presentation.\r\n\r\n"
            L"4. SIZE & SCREEN POSITION:\r\n"
            L"   • Alt + PageUp / Alt + PageDown : Increase / decrease subtitle font size (±2pt).\r\n"
            L"   • Alt + Up / Alt + Down         : Move subtitle higher or lower on screen (±10px).\r\n\r\n"
            L"5. SUBTITLE SYNC CORRECTION:\r\n"
            L"   • Shift + > : Advance subtitles by +0.5s.\r\n"
            L"   • Shift + < : Delay subtitles by -0.5s.\r\n\r\n"
            L"6. DUAL AUDIO TRACKS (A):\r\n"
            L"   • Press 'A' to switch between English, original language, or commentary tracks.\r\n"
        },
        {
            L"⌨️ 7. Keyboard Shortcuts Cheatsheet",
            L"=========================================================================\r\n"
            L"COMPLETE KEYBOARD SHORTCUTS CHEATSHEET\r\n"
            L"=========================================================================\r\n\r\n"
            L"PLAYBACK & NAVIGATION:\r\n"
            L"   Space          : Play / Pause\r\n"
            L"   X              : Stop\r\n"
            L"   Enter / F11    : Toggle Fullscreen\r\n"
            L"   Shift + F      : Cycle Next Display Fullscreen\r\n"
            L"   Left / Right   : Seek -5s / +5s (Shift+Ctrl: -10s / +30s)\r\n"
            L"   . / ,          : Step Next Frame / Prev Frame\r\n"
            L"   PageDown / Up  : Jump Next Marker / Prev Marker\r\n"
            L"   Shift+[ / ]    : Speed -0.25x / Speed +0.25x (0.5x to 2.0x)\r\n"
            L"   Backspace      : Reset Speed (1.0x)\r\n"
            L"   B / N          : Previous Track / Next Track\r\n\r\n"
            L"LOSSLESSCUT TIMELINE ZOOM & TRIMMING:\r\n"
            L"   [              : Set Loop Point A (Trim Start)\r\n"
            L"   ]              : Set Loop Point B (Trim End)\r\n"
            L"   Ctrl + [ / ]   : Set Loop Point A / B & Zoom into Point (8x)\r\n"
            L"   Ctrl + Z       : Zoom Timeline to Trim Selection (A-B Range)\r\n"
            L"   Alt + Z        : Zoom Timeline to Trim Range\r\n"
            L"   \\              : Clear A-B Loop\r\n"
            L"   Ctrl + \\       : Clear A-B Loop & Reset Timeline Zoom (1x)\r\n"
            L"   Ctrl + T       : Trim Video Clip (RealTrimmer Lossless Cut)\r\n"
            L"   Z              : Toggle Timeline Zoom (1x <-> 8x)\r\n"
            L"   Ctrl + Up/Down : Timeline Zoom In / Out (1x - 128x)\r\n"
            L"   Ctrl + + / -   : Timeline Zoom In / Out\r\n"
            L"   Ctrl + Wheel   : Zoom Timeline (over seekbar) or Canvas (over video)\r\n"
            L"   Shift + Wheel  : Zoom Timeline In / Out anywhere\r\n"
            L"   + / -          : Zoom Video Canvas In / Out (25% - 1000%)\r\n"
            L"   Ctrl + 0 / Num5: Reset Zoom & Pan (100% Centered)\r\n"
            L"   Mouse Drag     : Pan Zoomed Video Canvas (Left / Middle drag)\r\n"
            L"   Num 4/6/8/2    : Pan Video Frame Left / Right / Up / Down\r\n\r\n"
            L"AUDIO & EQUALIZER:\r\n"
            L"   M              : Mute / Unmute Audio\r\n"
            L"   Up / Down      : Volume Up / Volume Down (5%)\r\n"
            L"   Shift + D      : Toggle CyberLink Dialogue Clarifier\r\n"
            L"   Shift + S      : Toggle CyberLink Headphone 3D Virtual Surround (CLHP)\r\n"
            L"   Alt + D        : Cycle Dolby 3D Spatial Sound (Cinema / Headphone Atmos / Concert)\r\n"
            L"   Alt + U        : Toggle Audio Artifact Smoother / De-Clicker\r\n"
            L"   Shift + N      : Toggle Audio Normalizer (Night Mode)\r\n"
            L"   Shift + E      : Cycle Equalizer Presets (Rock, Pop, Bass, Cinema, etc.)\r\n"
            L"   A              : Cycle Audio Streams / Languages\r\n"
            L"   Shift + Z / X  : Audio Sync Advance (+50ms) / Delay (-50ms)\r\n"
            L"   Shift + C      : Reset Audio Sync (0ms)\r\n"
            L"   Ctrl+Shift+A   : Audio Ripper (Rip to MP3)\r\n\r\n"
            L"SUBTITLES:\r\n"
            L"   V              : Toggle Subtitles On / Off\r\n"
            L"   Shift + V      : Cycle Embedded Subtitle Stream\r\n"
            L"   Alt + V        : Cycle Subtitle Color (White, Yellow, Cyan)\r\n"
            L"   Alt + PgUp/Dn  : Subtitle Size (+2pt / -2pt)\r\n"
            L"   Alt + Up/Down  : Subtitle Position (+10px / -10px)\r\n"
            L"   Shift + > / <  : Subtitle Sync (+0.5s / -0.5s)\r\n\r\n"
            L"VIDEO, SHADERS & SONY BRAVIA:\r\n"
            L"   Shift + T      : Toggle CyberLink TrueTheater Lighting (CLEV Dynamic Luma)\r\n"
            L"   Shift + G      : Toggle Sonic CinePlayer 35mm Celluloid Film Grain\r\n"
            L"   Alt + S        : Cycle Real-Time Shaky Footage Stabilization (Smooth / Cinema Tripod)\r\n"
            L"   Ctrl + M       : Toggle PotPlayer Temporal Noise Reducer\r\n"
            L"   Ctrl + N       : Toggle PotPlayer 3D Noise Reduction (3DNR)\r\n"
            L"   Ctrl + D       : Cycle KMPlayer Motion-Adaptive Deinterlacing\r\n"
            L"   Shift + B      : Cycle Sony BRAVIA Engine (BRAVIA 1, BRAVIA 2, X-Reality)\r\n"
            L"   Alt + A        : Cycle Aspect Ratio (Auto, 16:9, 4:3, 21:9, CinemaScope, Stretch)\r\n"
            L"   H              : Cycle Hardware Acceleration (CPU, D3D11VA, DXVA2)\r\n"
            L"   C              : Cycle Color Filters (Teal & Orange, Vintage, Noir, etc.)\r\n"
            L"   Ctrl + P       : Cycle Pixel Shaders (Sharpen, Denoise, WarpSharp, etc.)\r\n"
            L"   Alt + R        : Rotate 90 Degrees\r\n"
            L"   Ctrl + F       : Mirror Horizontally (Flip)\r\n"
            L"   U              : Reset Colors (100%)\r\n"
            L"   W / Q          : Brightness (+5 / -5)\r\n"
            L"   R / E          : Contrast (+5% / -5%)\r\n"
            L"   Y              : Saturation (+5%)\r\n\r\n"
            L"TASKBAR & WINDOW MODES:\r\n"
            L"   Ctrl + B       : WinDVD Boss Key (Instant panic hide & mute)\r\n"
            L"   Ctrl + Alt + T : Dock Player to Windows Taskbar (TrayPlayer Mode)\r\n"
            L"   Ctrl + M       : Toggle Mini-Player (Picture-in-Picture)\r\n"
            L"   Ctrl + H       : Minimize to System Tray\r\n"
            L"   T              : Toggle Always On Top\r\n\r\n"
            L"QUICKTIME 7 PRO CONTROLS:\r\n"
            L"   J              : Shuttle Backward / Reverse (-1 Frame)\r\n"
            L"   L              : Shuttle Forward (+1 Frame)\r\n"
            L"   Ctrl + J       : Movie Properties / Track Inspector\r\n"
            L"   Ctrl + K       : QuickTime A/V Controls Drawer\r\n"
            L"   Ctrl+Shift+L   : Toggle Palindrome Loop (Bounce Back & Forth)\r\n\r\n"
            L"TOOLS & INTERFACE:\r\n"
            L"   F1             : Tutorial & Video Trimming Guide\r\n"
            L"   Ctrl + F1 / I  : MediaInfo Technical Inspector\r\n"
            L"   F5 / Alt + G   : Quick Control Center / Box\r\n"
            L"   Ctrl + G       : Real-Time Interactive Storyboard (Click scene to seek)\r\n"
            L"   Ctrl+Shift+G   : Export Animated GIF Clip\r\n"
            L"   Ctrl + S / E   : Capture Pristine Snapshot Frame\r\n"
            L"   F6 / Ctrl + L  : Toggle Playlist Drawer\r\n"
            L"   Tab            : Toggle Stats HUD Overlay\r\n"
            L"   K              : Cycle Player Skin (10 Iconic Skins)\r\n"
            L"   Ctrl+Shift+E   : Reveal File in Windows Explorer\r\n"
            L"   F2             : Rename File\r\n"
            L"   Ctrl + C       : Copy File / Frame to Clipboard\r\n"
            L"   Del            : Move File to Recycle Bin\r\n"
            L"   Alt + F4       : Exit StarPlayer\r\n"
        }
    };
    return s_topics;
}

struct TutorialDlgState {
    HWND hHeader;
    HWND hSubheader;
    HWND hList;
    HWND hEdit;
    HWND hFooter;
    HFONT hFontTitle;
    HFONT hFontSub;
    HFONT hFontList;
    HFONT hFontText;
    HFONT hFontFooter;
    HBRUSH hBrDark;
    HBRUSH hBrList;
    HBRUSH hBrEdit;
};

static LRESULT CALLBACK TutorialWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    TutorialDlgState* state = reinterpret_cast<TutorialDlgState*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));

    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCT* cs = reinterpret_cast<CREATESTRUCT*>(lParam);
        state = new TutorialDlgState();
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));

        // Modern, high-DPI crisp Segoe UI typography hierarchy
        state->hFontTitle = CreateFontW(-19, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        state->hFontSub = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        state->hFontList = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        state->hFontText = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        state->hFontFooter = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

        // Professional dark slate brushes
        state->hBrDark = CreateSolidBrush(RGB(22, 24, 30));
        state->hBrList = CreateSolidBrush(RGB(28, 31, 40));
        state->hBrEdit = CreateSolidBrush(RGB(15, 17, 22));

        // Create Title and Subtitle labels
        state->hHeader = CreateWindowExW(0, L"STATIC",
                                         STARPLAYER_FULL_NAME_W L" — Feature Tutorial & Video Trimming Guide",
                                         WS_CHILD | WS_VISIBLE | SS_LEFT,
                                         18, 12, 980, 26, hwnd, NULL, cs->hInstance, NULL);
        SendMessageW(state->hHeader, WM_SETFONT, (WPARAM)state->hFontTitle, TRUE);

        state->hSubheader = CreateWindowExW(0, L"STATIC",
                                            L"Native Direct3D 11 Hardware Decoding • LosslessCut Timeline Zoom • RealTrimmer • Sony BRAVIA Engine",
                                            WS_CHILD | WS_VISIBLE | SS_LEFT,
                                            18, 38, 980, 20, hwnd, NULL, cs->hInstance, NULL);
        SendMessageW(state->hSubheader, WM_SETFONT, (WPARAM)state->hFontSub, TRUE);

        // Create Topic Listbox
        state->hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                       WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                                       18, 66, 290, 580, hwnd, (HMENU)201, cs->hInstance, NULL);
        SendMessageW(state->hList, WM_SETFONT, (WPARAM)state->hFontList, TRUE);

        // Create Content Edit Box
        state->hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                                       320, 66, 680, 580, hwnd, (HMENU)202, cs->hInstance, NULL);
        SendMessageW(state->hEdit, WM_SETFONT, (WPARAM)state->hFontText, TRUE);
        SendMessageW(state->hEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(18, 18));

        // Create Footer Status / Hint label
        state->hFooter = CreateWindowExW(0, L"STATIC",
                                         L"💡 Shortcuts: Press ESC to close • Press Z to toggle timeline zoom • Ctrl+Wheel over seekbar zooms timeline",
                                         WS_CHILD | WS_VISIBLE | SS_LEFT,
                                         18, 660, 980, 22, hwnd, NULL, cs->hInstance, NULL);
        SendMessageW(state->hFooter, WM_SETFONT, (WPARAM)state->hFontFooter, TRUE);

        // Populate topics
        const auto& topics = GetTutorialTopics();
        for (const auto& t : topics) {
            SendMessageW(state->hList, LB_ADDSTRING, 0, (LPARAM)t.title);
        }

        int initIdx = (int)reinterpret_cast<INT_PTR>(cs->lpCreateParams);
        if (initIdx < 0 || initIdx >= (int)topics.size()) initIdx = 0;
        SendMessageW(state->hList, LB_SETCURSEL, initIdx, 0);
        SetWindowTextW(state->hEdit, topics[initIdx].content);

        // Center on parent with comfortable 1040 x 720 size
        RECT rcP;
        GetWindowRect(cs->hwndParent ? cs->hwndParent : GetDesktopWindow(), &rcP);
        int pw = rcP.right - rcP.left, ph = rcP.bottom - rcP.top;
        int dw = 1040, dh = 720;
        SetWindowPos(hwnd, HWND_TOP, rcP.left + (pw - dw) / 2, rcP.top + (ph - dh) / 2, dw, dh, SWP_SHOWWINDOW);

        return 0;
    }
    case WM_SIZE: {
        if (state && wParam != SIZE_MINIMIZED) {
            int w = LOWORD(lParam);
            int h = HIWORD(lParam);
            int pad = 18;
            int listW = 290;
            int headerH = 62;
            int footerH = 26;
            int contentY = headerH;
            int contentH = (std::max)(120, h - contentY - footerH - 14);
            int editX = pad + listW + 12;
            int editW = (std::max)(220, w - editX - pad);

            if (state->hHeader) {
                SetWindowPos(state->hHeader, NULL, pad, 12, (std::max)(100, w - pad * 2), 24, SWP_NOZORDER);
            }
            if (state->hSubheader) {
                SetWindowPos(state->hSubheader, NULL, pad, 36, (std::max)(100, w - pad * 2), 18, SWP_NOZORDER);
            }
            if (state->hList) {
                SetWindowPos(state->hList, NULL, pad, contentY, listW, contentH, SWP_NOZORDER);
            }
            if (state->hEdit) {
                SetWindowPos(state->hEdit, NULL, editX, contentY, editW, contentH, SWP_NOZORDER);
            }
            if (state->hFooter) {
                SetWindowPos(state->hFooter, NULL, pad, h - footerH - 8, (std::max)(100, w - pad * 2), footerH, SWP_NOZORDER);
            }
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = 800;
        mmi->ptMinTrackSize.y = 540;
        return 0;
    }
    case WM_COMMAND: {
        WORD id = LOWORD(wParam);
        WORD code = HIWORD(wParam);
        if (id == 201 && code == LBN_SELCHANGE) {
            int sel = (int)SendMessageW(state->hList, LB_GETCURSEL, 0, 0);
            const auto& topics = GetTutorialTopics();
            if (sel >= 0 && sel < (int)topics.size()) {
                SetWindowTextW(state->hEdit, topics[sel].content);
            }
            return 0;
        }
        break;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORDLG: {
        HDC hdc = (HDC)wParam;
        HWND hCtrl = (HWND)lParam;
        SetBkColor(hdc, RGB(22, 24, 30));
        if (state && hCtrl == state->hHeader) {
            SetTextColor(hdc, RGB(255, 195, 45)); // PotPlayer Amber accent
        } else if (state && hCtrl == state->hSubheader) {
            SetTextColor(hdc, RGB(150, 168, 192));
        } else if (state && hCtrl == state->hFooter) {
            SetTextColor(hdc, RGB(130, 146, 168));
        } else {
            SetTextColor(hdc, RGB(220, 228, 238));
        }
        return (LRESULT)state->hBrDark;
    }
    case WM_CTLCOLORLISTBOX: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc, RGB(28, 31, 40));
        SetTextColor(hdc, RGB(235, 240, 248));
        return (LRESULT)state->hBrList;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc, RGB(15, 17, 22));
        SetTextColor(hdc, RGB(225, 232, 242));
        return (LRESULT)state->hBrEdit;
    }
    case WM_KEYDOWN: {
        if (wParam == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_DESTROY: {
        if (state) {
            if (state->hFontTitle) DeleteObject(state->hFontTitle);
            if (state->hFontSub) DeleteObject(state->hFontSub);
            if (state->hFontList) DeleteObject(state->hFontList);
            if (state->hFontText) DeleteObject(state->hFontText);
            if (state->hFontFooter) DeleteObject(state->hFontFooter);
            if (state->hBrDark) DeleteObject(state->hBrDark);
            if (state->hBrList) DeleteObject(state->hBrList);
            if (state->hBrEdit) DeleteObject(state->hBrEdit);
            delete state;
            SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void CTutorialDialog::Show(HWND hwndParent, int initialTopicIndex) {
    HINSTANCE hInst = (HINSTANCE)GetWindowLongPtr(hwndParent, GWLP_HINSTANCE);
    if (!hInst) hInst = GetModuleHandleW(NULL);

    WNDCLASSEXW wcex = { sizeof(WNDCLASSEXW) };
    if (!GetClassInfoExW(hInst, SZ_TUTORIAL_CLASS, &wcex)) {
        wcex.style = CS_HREDRAW | CS_VREDRAW;
        wcex.lpfnWndProc = TutorialWndProc;
        wcex.hInstance = hInst;
        wcex.hCursor = LoadCursor(NULL, IDC_ARROW);
        wcex.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wcex.lpszClassName = SZ_TUTORIAL_CLASS;
        wcex.hIcon = LoadIcon(hInst, MAKEINTRESOURCE(IDI_APP_ICON));
        wcex.hIconSm = wcex.hIcon;
        RegisterClassExW(&wcex);
    }

    HWND hwndDlg = CreateWindowExW(
        WS_EX_APPWINDOW,
        SZ_TUTORIAL_CLASS,
        STARPLAYER_FULL_NAME_W L" — Feature Tutorial & Video Trimming Guide",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_CLIPCHILDREN | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 1040, 720,
        hwndParent, NULL, hInst, reinterpret_cast<LPVOID>(static_cast<INT_PTR>(initialTopicIndex)));

    if (hwndDlg) {
        ShowWindow(hwndDlg, SW_SHOW);
        UpdateWindow(hwndDlg);
        SetForegroundWindow(hwndDlg);
    }
}
