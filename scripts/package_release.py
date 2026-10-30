"""
StarPlayer v1.7.0 - Dual-Architecture Portable Release Packager
Generates dist/StarPlayer_v1.7.0_Portable and dist/StarPlayer_v1.7.0_Portable.zip
"""

import os
import sys
import shutil
import zipfile
import struct

def get_pe_arch(filepath):
    try:
        with open(filepath, 'rb') as f:
            if f.read(2) != b'MZ':
                return "Not a valid PE (missing MZ)"
            f.seek(0x3C)
            pe_offset = struct.unpack('<I', f.read(4))[0]
            f.seek(pe_offset)
            if f.read(4) != b'PE\0\0':
                return "Not a valid PE (missing PE header)"
            machine = struct.unpack('<H', f.read(2))[0]
            if machine == 0x8664:
                return "x64 (AMD64)"
            elif machine == 0x014C:
                return "x86 (I386)"
            return f"Unknown (0x{machine:04X})"
    except Exception as e:
        return f"Error: {e}"

def main():
    root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    dist_dir = os.path.join(root, "dist")
    package_name = "StarPlayer_v1.7.0_Portable"
    target_dir = os.path.join(dist_dir, package_name)

    print("=" * 60)
    print(" Packaging StarPlayer v1.7.0 Dual-Architecture Portable Release")
    print("=" * 60)

    if os.path.exists(target_dir):
        print(f"Cleaning previous package directory: {target_dir}")
        shutil.rmtree(target_dir)

    os.makedirs(target_dir, exist_ok=True)

    # 1. Prepare x64 folder
    x64_src = os.path.join(root, "build", "Release")
    x64_dst = os.path.join(target_dir, "StarPlayer_x64")
    os.makedirs(x64_dst, exist_ok=True)
    print(f"\n[1/5] Bundling 64-bit binaries from {x64_src}...")

    x64_files = [
        "StarPlayer.exe",
        "StarPlayerShellExt.dll",
        "yt-dlp.exe",
        "avcodec-63.dll",
        "avdevice-63.dll",
        "avfilter-12.dll",
        "avformat-63.dll",
        "avutil-61.dll",
        "swresample-7.dll",
        "swscale-10.dll"
    ]
    for fn in x64_files:
        src_path = os.path.join(x64_src, fn)
        dst_path = os.path.join(x64_dst, fn)
        if os.path.exists(src_path):
            shutil.copy2(src_path, dst_path)
            arch = get_pe_arch(dst_path) if fn.endswith(('.exe', '.dll')) else ""
            size_mb = os.path.getsize(dst_path) / (1024 * 1024)
            print(f"  + {fn:<24} ({size_mb:>6.2f} MB) [{arch}]")
        else:
            print(f"  ! WARNING: Missing {src_path}")

    # 2. Prepare x86 folder
    x86_src = os.path.join(root, "build32", "Release")
    x86_dst = os.path.join(target_dir, "StarPlayer_x86")
    os.makedirs(x86_dst, exist_ok=True)
    print(f"\n[2/5] Bundling 32-bit binaries from {x86_src}...")

    x86_files = [
        "StarPlayer.exe",
        "StarPlayerShellExt.dll",
        "yt-dlp.exe",
        "avcodec-lav-63.dll",
        "avformat-lav-63.dll",
        "avutil-lav-61.dll",
        "swresample-lav-7.dll",
        "swscale-lav-10.dll"
    ]
    for fn in x86_files:
        src_path = os.path.join(x86_src, fn)
        dst_path = os.path.join(x86_dst, fn)
        if os.path.exists(src_path):
            shutil.copy2(src_path, dst_path)
            arch = get_pe_arch(dst_path) if fn.endswith(('.exe', '.dll')) else ""
            size_mb = os.path.getsize(dst_path) / (1024 * 1024)
            print(f"  + {fn:<24} ({size_mb:>6.2f} MB) [{arch}]")
        else:
            print(f"  ! WARNING: Missing {src_path}")

    # 3. Copy Icon & Assets
    print("\n[3/5] Copying branding and assets...")
    ico_src = os.path.join(root, "src", "starplayer.ico")
    if os.path.exists(ico_src):
        shutil.copy2(ico_src, os.path.join(target_dir, "starplayer.ico"))
        print(f"  + starplayer.ico copied")

    # 4. Generate Launcher & Shell Helper Scripts
    print("\n[4/5] Generating launcher and batch scripts...")
    
    # Root StarPlayer.bat launcher
    launcher_bat = os.path.join(target_dir, "StarPlayer.bat")
    with open(launcher_bat, "w", encoding="utf-8") as f:
        f.write("@echo off\r\n")
        f.write("rem StarPlayer Universal Launcher (auto-detects architecture)\r\n")
        f.write("if defined PROCESSOR_ARCHITEW6432 (\r\n")
        f.write("    start \"\" \"%~dp0StarPlayer_x64\\StarPlayer.exe\" %*\r\n")
        f.write(") else if \"%PROCESSOR_ARCHITECTURE%\"==\"AMD64\" (\r\n")
        f.write("    start \"\" \"%~dp0StarPlayer_x64\\StarPlayer.exe\" %*\r\n")
        f.write(") else (\r\n")
        f.write("    start \"\" \"%~dp0StarPlayer_x86\\StarPlayer.exe\" %*\r\n")
        f.write(")\r\n")
    print(f"  + StarPlayer.bat (Universal Architecture Launcher)")

    # Register x64
    reg_x64 = os.path.join(target_dir, "Register_ShellExt_x64.bat")
    with open(reg_x64, "w", encoding="utf-8") as f:
        f.write("@echo off\r\n")
        f.write("echo Registering StarPlayer 64-bit Shell Extension...\r\n")
        f.write("regsvr32 /s \"%~dp0StarPlayer_x64\\StarPlayerShellExt.dll\"\r\n")
        f.write("echo Registration completed successfully.\r\n")
        f.write("pause\r\n")
    print(f"  + Register_ShellExt_x64.bat")

    # Register x86
    reg_x86 = os.path.join(target_dir, "Register_ShellExt_x86.bat")
    with open(reg_x86, "w", encoding="utf-8") as f:
        f.write("@echo off\r\n")
        f.write("echo Registering StarPlayer 32-bit (WOW64) Shell Extension...\r\n")
        f.write("regsvr32 /s \"%~dp0StarPlayer_x86\\StarPlayerShellExt.dll\"\r\n")
        f.write("echo Registration completed successfully.\r\n")
        f.write("pause\r\n")
    print(f"  + Register_ShellExt_x86.bat")

    # Unregister
    unreg_bat = os.path.join(target_dir, "Unregister_ShellExt.bat")
    with open(unreg_bat, "w", encoding="utf-8") as f:
        f.write("@echo off\r\n")
        f.write("echo Unregistering StarPlayer Shell Extensions...\r\n")
        f.write("regsvr32 /u /s \"%~dp0StarPlayer_x64\\StarPlayerShellExt.dll\" 2>nul\r\n")
        f.write("regsvr32 /u /s \"%~dp0StarPlayer_x86\\StarPlayerShellExt.dll\" 2>nul\r\n")
        f.write("echo Unregistration completed.\r\n")
        f.write("pause\r\n")
    print(f"  + Unregister_ShellExt.bat")

    # README.txt
    readme_path = os.path.join(target_dir, "README.txt")
    with open(readme_path, "w", encoding="utf-8") as f:
        f.write("===============================================================================\n")
        f.write("                    StarPlayer v1.7.0 - Portable Distribution                  \n")
        f.write("===============================================================================\n\n")
        f.write("OVERVIEW:\n")
        f.write("  StarPlayer is a high-performance modern media player and Windows Preview\n")
        f.write("  Handler shell extension powered by FFmpeg, Direct3D 11, and WASAPI.\n\n")
        f.write("NEW IN v1.7.0 (PANTHEON SKINS, TRAY-PLAYER, ASPECT RATIO & AUDIO RIPPER):\n")
        f.write("  [1] Winamp Classic & VLC Minimalist Skins (8 Skins Pantheon):\n")
        f.write("      - Winamp Classic (SKIN_WINAMP): Dark zinc chassis (#24262C), fluorescent\n")
        f.write("        matrix green timecode (#00FF40), Winamp lightning bolt emblem, beveled\n")
        f.write("        3D buttons, and ribbed horizontal volume slider.\n")
        f.write("      - VLC Minimalist (SKIN_VLC): Slate gray control chassis (#30343A), signature\n")
        f.write("        Safety Orange seekbar and highlights (#FF8800), and traffic cone emblem.\n")
        f.write("      - Total 8 Skins: Modern Dark, Retro WMP, Minimal Compact, RealPlayer,\n")
        f.write("        PotPlayer Onyx & Amber, KMPlayer Royal Violet, Winamp Classic, and VLC.\n")
        f.write("  [2] System Tray Integration ('Tray-Player') & Toast Notifications (Ctrl + H):\n")
        f.write("      - Minimize to notification area / system tray for seamless background audio.\n")
        f.write("      - Full tray popup menu (Play/Pause, Next, Prev, Mute, Ripper, Restore, Exit).\n")
        f.write("      - Balloon / Toast notifications on track change with media title.\n")
        f.write("  [3] Aspect Ratio Overrides (Shift + A):\n")
        f.write("      - Cycle between Original (Auto), 16:9 (Widescreen), 4:3 (Standard TV),\n")
        f.write("        21:9 (UltraWide Cinema), and Fill / Stretch to Window with real-time OSD.\n")
        f.write("  [4] Multi-Stream Subtitle Engine & Subtitle Color Customization:\n")
        f.write("      - Cycle embedded subtitle streams in MKV/MP4/TS containers (Shift + V).\n")
        f.write("      - Cycle subtitle color styling: Pure White, Cinema Yellow, and Cyan Blue (Alt + V).\n")
        f.write("  [5] Audio Ripper (Ctrl + Shift + A):\n")
        f.write("      - Losslessly extract or encode audio tracks from any video directly to\n")
        f.write("        MP3 or WAV in the user's Music directory.\n\n")
        f.write("KEYBOARD SHORTCUTS:\n")
        f.write("  Space / P       : Play / Pause\n")
        f.write("  Shift + A       : Cycle Aspect Ratio (Original / 16:9 / 4:3 / 21:9 / Fill)\n")
        f.write("  Ctrl + Shift + A: Audio Ripper (Extract video audio to MP3 / WAV)\n")
        f.write("  A               : Cycle Audio Stream / Track\n")
        f.write("  Shift + V       : Cycle Subtitle Stream / Track\n")
        f.write("  Alt + V         : Cycle Subtitle Color (White / Cinema Yellow / Cyan Blue)\n")
        f.write("  V               : Toggle Subtitles On/Off\n")
        f.write("  Ctrl + H        : Minimize to System Tray ('Tray-Player')\n")
        f.write("  Ctrl + U        : Open Web Stream / YouTube URL\n")
        f.write("  Alt + G         : Toggle Quick Control Center (Box)\n")
        f.write("  Ctrl + P        : Cycle Pixel Shaders (Sharpen / Denoise / Remap 16-235 / Contour / etc.)\n")
        f.write("  Shift + Z / X   : Fine-Tune Audio Sync (+50ms / -50ms)\n")
        f.write("  Shift + C       : Reset Audio Sync to 0ms\n")
        f.write("  F / F11         : Toggle Fullscreen\n")
        f.write("  Shift + F       : Cycle Fullscreen to Next Display Monitor\n")
        f.write("  H               : Cycle Hardware Acceleration (Software / D3D11VA / DXVA2)\n")
        f.write("  C               : Cycle Cinematic Color Filter Presets\n")
        f.write("  Ctrl + L        : Load External Subtitle File\n")
        f.write("  Shift + > / <   : Adjust Subtitle Sync (+0.5s / -0.5s)\n")
        f.write("  Ctrl + M        : Mini-Player (Picture-in-Picture) Mode\n")
        f.write("  F8 / L          : Toggle Playlist Drawer\n")
        f.write("  K               : Cycle UI Skin (All 8 Skins: Modern, WMP, Minimal, RealPlayer, PotPlayer, KMPlayer, Winamp, VLC)\n")
        f.write("  Tab             : Toggle Real-Time Stats HUD\n")
        f.write("  Alt + R         : Rotate Video 90 Degrees\n")
        f.write("  Ctrl + F        : Mirror / Flip Video Horizontally\n")
        f.write("  Shift + E       : Cycle 10-Band Audio Equalizer Presets\n")
        f.write("  Shift + N       : Toggle Audio Normalizer (Night Mode)\n")
        f.write("  Ctrl + T        : Video Trimmer (Lossless Clip Export)\n")
        f.write("  Ctrl + S        : Capture Snapshot (Saved to Pictures + Clipboard)\n")
        f.write("  Ctrl + G        : Generate Storyboard Contact Sheet\n")
        f.write("  Ctrl + Shift + G: Export Animated GIF Clip\n")
        f.write("  Ctrl + I        : MediaInfo Technical Inspector\n\n")
        f.write("HOW TO USE:\n")
        f.write("  - Double-click 'StarPlayer.bat' to launch the appropriate version automatically.\n")
        f.write("  - Or directly run StarPlayer_x64\\StarPlayer.exe (or StarPlayer_x86\\StarPlayer.exe).\n")
        f.write("  - Run Register_ShellExt_x64.bat (as Administrator) to enable File Explorer\n")
        f.write("    Rich Preview Pane playback inside Windows Explorer.\n\n")
        f.write("===============================================================================\n")
    print(f"  + README.txt")

    # 5. Create ZIP Archive
    zip_path = os.path.join(dist_dir, f"{package_name}.zip")
    print(f"\n[5/5] Compressing into {zip_path}...")
    with zipfile.ZipFile(zip_path, 'w', zipfile.ZIP_DEFLATED) as zf:
        for root_d, dirs, files in os.walk(target_dir):
            for file in files:
                abs_f = os.path.join(root_d, file)
                rel_f = os.path.relpath(abs_f, dist_dir)
                zf.write(abs_f, rel_f)

    zip_size_mb = os.path.getsize(zip_path) / (1024 * 1024)
    print(f"\nPackage created successfully!")
    print(f"  Directory: {target_dir}")
    print(f"  Zip File : {zip_path} ({zip_size_mb:.2f} MB)")
    print("=" * 60)

if __name__ == "__main__":
    main()
