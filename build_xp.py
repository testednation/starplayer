# =========================================================================
# StarPlayer Windows XP SP3 Build Script (MinGW32 GCC)
# =========================================================================
import os, subprocess, shutil

build_dir = r"C:\StarPlayer\build_xp"
dist_dir = r"C:\StarPlayer\dist"
os.makedirs(build_dir, exist_ok=True)
os.makedirs(dist_dir, exist_ok=True)

gxx = r"C:\contextredone\toolchain\mingw32\bin\g++.exe"
windres = r"C:\contextredone\toolchain\mingw32\bin\windres.exe"

sources = [
    r"src\ClassFactory.cpp",
    r"src\ShellContextMenu.cpp",
    r"src\VideoRenderer.cpp",
    r"src\AudioRendererDSound.cpp",
    r"src\UIOverlay.cpp",
    r"src\PlayerEngine.cpp",
    r"src\PreviewHandler.cpp",
    r"src\ThumbnailProvider.cpp",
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
    r"src\VisualizerPresets.cpp",
    r"src\App\main_app.cpp"
]

include_dirs = ["-Isrc", "-Ideps/ffmpeg/include"]
cflags = ["-std=c++17", "-O2", "-DSTARPLAYER_XP", "-DSTARPLAYER_X86", "-mwin32"]

rc_obj = os.path.join(build_dir, "StarPlayer_rc.o")
subprocess.run([windres, "-i", r"src\StarPlayer.rc", "-o", rc_obj, "--include-dir=src"], cwd=r"C:\StarPlayer", check=True)

objs = [rc_obj]
for src in sources:
    obj_name = os.path.splitext(os.path.basename(src))[0] + ".o"
    obj_path = os.path.join(build_dir, obj_name)
    objs.append(obj_path)
    subprocess.run([gxx] + cflags + include_dirs + ["-c", src, "-o", obj_path], cwd=r"C:\StarPlayer", check=True)

out_exe = os.path.join(build_dir, "StarPlayer_XP.exe")
link_flags = [
    "-municode", "-mwindows", "-Wl,--subsystem,windows:5.01",
    "-Ldeps/ffmpeg_x86/mingw_lib", "-static-libgcc", "-static-libstdc++",
    "-Wl,-Bstatic", "-lstdc++", "-lpthread", "-Wl,-Bdynamic",
    "-lavformat", "-lavcodec", "-lavutil", "-lswscale", "-lswresample",
    "-ldsound", "-lole32", "-loleaut32", "-lshlwapi", "-ladvapi32",
    "-luser32", "-lgdi32", "-lcomctl32", "-lshell32", "-lcomdlg32",
    "-luuid", "-lmsimg32", "-lgdiplus", "-lurlmon", "-lwininet", "-lwinmm"
]
subprocess.run([gxx] + objs + link_flags + ["-o", out_exe], cwd=r"C:\StarPlayer", check=True)

# Installer
setup_src = r"src\Installer\StarPlayerSetup.cpp"
setup_obj = os.path.join(build_dir, "StarPlayerSetup.o")
subprocess.run([gxx] + cflags + ["-Isrc", "-c", setup_src, "-o", setup_obj], cwd=r"C:\StarPlayer", check=True)
out_setup = os.path.join(build_dir, "StarPlayerSetup_XP.exe")
setup_link_flags = [
    "-mwindows", "-Wl,--subsystem,windows:5.01", "-static-libgcc", "-static-libstdc++",
    "-Wl,-Bstatic", "-lstdc++", "-lpthread", "-Wl,-Bdynamic",
    "-lole32", "-loleaut32", "-lshlwapi", "-ladvapi32", "-luser32", "-lgdi32",
    "-lcomctl32", "-lshell32", "-lcomdlg32", "-luuid", "-lmsimg32", "-lgdiplus",
    "-lurlmon", "-lwininet"
]
subprocess.run([gxx, setup_obj, rc_obj] + setup_link_flags + ["-o", out_setup], cwd=r"C:\StarPlayer", check=True)

print("StarPlayer Windows XP build completed successfully!")
