"""
StarPlayer - Standalone Inline FFmpeg Downloader Script
Downloads and extracts FFmpeg runtime dependencies into deps/ or %LOCALAPPDATA%/StarPlayer/ffmpeg
"""

import os
import sys
import urllib.request
import zipfile
import shutil

X64_URL = "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl-shared.zip"
X86_URL = "https://github.com/defisym/FFmpeg-Builds-Win32/releases/download/latest/ffmpeg-master-latest-win32-gpl-shared.zip"

def download_progress(blocks, block_size, total_size):
    if total_size > 0:
        downloaded = blocks * block_size
        pct = min(100.0, (downloaded / total_size) * 100.0)
        mb_down = downloaded / (1024 * 1024)
        mb_total = total_size / (1024 * 1024)
        print(f"\r  Downloading: {mb_down:.1f} MB / {mb_total:.1f} MB ({pct:.1f}%)", end="", flush=True)

def download_and_extract(url, target_dir):
    os.makedirs(target_dir, exist_ok=True)
    temp_zip = os.path.join(target_dir, "temp_ffmpeg.zip")
    extract_temp = os.path.join(target_dir, "temp_extract")

    print(f"Connecting to: {url}")
    try:
        urllib.request.urlretrieve(url, temp_zip, reporthook=download_progress)
        print("\nDownload complete. Extracting archive...")
        
        with zipfile.ZipFile(temp_zip, 'r') as zf:
            zf.extractall(extract_temp)

        bin_target = os.path.join(target_dir, "bin")
        os.makedirs(bin_target, exist_ok=True)

        found_count = 0
        for root, dirs, files in os.walk(extract_temp):
            for file in files:
                if file.endswith(".dll") or file.endswith(".exe"):
                    shutil.copy2(os.path.join(root, file), os.path.join(bin_target, file))
                    found_count += 1

        print(f"Installed {found_count} binary files into: {bin_target}")

        # Cleanup
        os.remove(temp_zip)
        shutil.rmtree(extract_temp, ignore_errors=True)
        return True
    except Exception as e:
        print(f"\nError downloading FFmpeg: {e}")
        return False

def main():
    root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    arch = "x64" if (len(sys.argv) < 2 or sys.argv[1] != "x86") else "x86"
    
    target_dir = os.path.join(root, "deps", "ffmpeg" if arch == "x64" else "ffmpeg_x86")
    url = X64_URL if arch == "x64" else X86_URL

    print("=" * 60)
    print(f" StarPlayer Inline FFmpeg Downloader ({arch})")
    print("=" * 60)
    print(f"Target Directory: {target_dir}")

    ok = download_and_extract(url, target_dir)
    if ok:
        print(f"\nSuccessfully installed FFmpeg {arch} to {target_dir}")
    else:
        print(f"\nFailed to install FFmpeg {arch}")
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
