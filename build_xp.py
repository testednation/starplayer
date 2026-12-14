# =========================================================================
# StarPlayer Windows XP SP3 Build Script (MinGW32 / w64devkit GCC)
# =========================================================================
import os
import sys
import subprocess
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.abspath(__file__))
build_dir = os.path.join(ROOT, "build_xp")
dist_dir = os.path.join(ROOT, "dist")
os.makedirs(build_dir, exist_ok=True)
os.makedirs(dist_dir, exist_ok=True)

gxx_candidates = [
    r"C:\tools\w64devkit\bin\i686-w64-mingw32-g++.exe",
    r"C:\contextredone\toolchain\mingw32\bin\g++.exe",
]
gxx = next((p for p in gxx_candidates if os.path.exists(p)), "i686-w64-mingw32-g++")
windres_candidates = [
    r"C:\tools\w64devkit\bin\windres.exe",
    r"C:\contextredone\toolchain\mingw32\bin\windres.exe",
]
windres = next((p for p in windres_candidates if os.path.exists(p)), "windres")

sources = [
    r"src\ClassFactory.cpp",
    r"src\ShellContextMenu.cpp",
    r"src\VideoRenderer.cpp",
    r"src\AudioRendererDSound.cpp",
    r"src\UIOverlay.cpp",
    r"src\PlayerEngine.cpp",
    r"src\PreviewHandler.cpp",
    r"src\ThumbnailProvider.cpp",
    r"src\WicDecoder.cpp",
    r"src\MftDecoder.cpp",
    r"src\ShellNamespace.cpp",
    r"src\SystemCodecs.cpp",
    r"src\App\StarPlayerApp.cpp",
    r"src\App\PotPlayerMenu.cpp",
    r"src\App\TutorialDialog.cpp",
    r"src\App\StoryboardDialog.cpp",
    r"src\App\MediaInfoDialog.cpp",
    r"src\App\QuickControlDialog.cpp",
    r"src\App\FFmpegDownloader.cpp",
    r"src\App\RealDownloaderDialog.cpp",
    r"src\App\JumpTimeDialog.cpp",
    r"src\App\ChapterListDialog.cpp",
    r"src\App\VideoRecorder.cpp",
    r"src\App\RadioBrowserDialog.cpp",
    r"src\App\SubtitleSearchDialog.cpp",
    r"src\App\SleepTimerDialog.cpp",
    r"src\App\GifOptionsDialog.cpp",
    r"src\App\BookmarkDialog.cpp",
    r"src\App\AudioCdDialog.cpp",
    r"src\App\EqEditorDialog.cpp",
    r"src\App\CodecManagerDialog.cpp",
    r"src\App\TaskbarIntegration.cpp",
    r"src\App\TaskbarPlayerBar.cpp",
    r"src\App\JplaySettingsDialog.cpp",
    r"src\App\SvpControlDialog.cpp",
    r"src\App\TrueTheaterDialog.cpp",
    r"src\App\VlcEffectsDialog.cpp",
    r"src\App\SmartLibraryDialog.cpp",
    r"src\App\BatchTranscoderDialog.cpp",
    r"src\App\RemoteControlServer.cpp",
    r"src\App\SceneSearchDialog.cpp",
    r"src\VisualizerPresets.cpp",
    r"src\App\main_app.cpp",
]

include_dirs = ["-Isrc", "-Ideps/ffmpeg/include"]
cflags = [
    "-std=c++17", "-O2", "-m32",
    "-DSTARPLAYER_XP", "-DSTARPLAYER_X86",
    "-D_WIN32_WINNT=0x0601", "-DNTDDI_VERSION=0x06010000",
    "-DUNICODE", "-D_UNICODE", "-mwin32",
    "-fpermissive", "-Wno-narrowing", "-Wno-write-strings",
]

print(f"Using compiler: {gxx}")
rc_obj = os.path.join(build_dir, "StarPlayer_rc.o")
subprocess.run(
    [windres, "-F", "pe-i386", "-i", r"src\StarPlayer.rc", "-o", rc_obj, "--include-dir=src"],
    cwd=ROOT, check=True
)

def compile_one(src):
    obj_name = os.path.splitext(os.path.basename(src))[0] + ".o"
    obj_path = os.path.join(build_dir, obj_name)
    cmd = [gxx] + cflags + include_dirs + ["-c", src, "-o", obj_path]
    res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Failed compiling {src}:\n{res.stdout}\n{res.stderr}")
    return obj_path

objs = [rc_obj]
with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
    futs = [ex.submit(compile_one, s) for s in sources]
    for f in futs:
        objs.append(f.result())

out_exe = os.path.join(build_dir, "StarPlayer_XP.exe")
link_flags = [
    "-m32", "-municode", "-mwindows", "-Wl,--subsystem,windows:5.01",
    "-Ldeps/ffmpeg_x86/mingw_lib", "-Ldeps/ffmpeg_x86/lib",
    "-static-libgcc", "-static-libstdc++",
    "-Wl,-Bstatic", "-lstdc++", "-lpthread", "-Wl,-Bdynamic",
    "-lavformat", "-lavcodec", "-lavutil", "-lswscale", "-lswresample",
    "-ldsound", "-lole32", "-loleaut32", "-lshlwapi", "-ladvapi32",
    "-luser32", "-lgdi32", "-lcomctl32", "-lshell32", "-lcomdlg32",
    "-luuid", "-lmsimg32", "-lgdiplus", "-lurlmon", "-lwininet",
    "-lwinmm", "-lws2_32", "-lwindowscodecs", "-lmfplat", "-lmfuuid"
]
res = subprocess.run([gxx] + objs + link_flags + ["-o", out_exe], cwd=ROOT, capture_output=True, text=True)
if res.returncode != 0:
    print(res.stdout)
    print(res.stderr)
    sys.exit(res.returncode)

print(f"StarPlayer Windows XP build succeeded: {out_exe} ({os.path.getsize(out_exe)} bytes)")
