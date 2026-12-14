cmake_minimum_required(VERSION 3.20)
project(StarPlayer LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    # All source files are UTF-8; enforce UTF-8 source & execution charset for C/C++
    # (scoped so rc.exe is not passed /utf-8) to prevent Windows-1252 mojibake.
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/deps/ffmpeg")
    set(FFMPEG_DELAYLOAD_LIST
        "/DELAYLOAD:avformat-63.dll"
        "/DELAYLOAD:avcodec-63.dll"
        "/DELAYLOAD:avutil-61.dll"
        "/DELAYLOAD:swscale-10.dll"
        "/DELAYLOAD:swresample-7.dll"
    )
    add_compile_definitions(STARPLAYER_X64)
else()
    set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/deps/ffmpeg_x86")
    set(FFMPEG_DELAYLOAD_LIST
        "/DELAYLOAD:avformat-lav-63.dll"
        "/DELAYLOAD:avcodec-lav-63.dll"
        "/DELAYLOAD:avutil-lav-61.dll"
        "/DELAYLOAD:swscale-lav-10.dll"
        "/DELAYLOAD:swresample-lav-7.dll"
    )
    add_compile_definitions(STARPLAYER_X86)
endif()

include_directories("${CMAKE_CURRENT_SOURCE_DIR}/deps/ffmpeg/include")
link_directories("${FFMPEG_ROOT}/lib")

set(FFMPEG_LIBS
    avformat
    avcodec
    avutil
    swscale
    swresample
)

set(WIN_LIBS
    d3d11
    dxgi
    ole32
    oleaut32
    shlwapi
    advapi32
    user32
    gdi32
    comctl32
    shell32
    comdlg32
    uuid
    delayimp
    msimg32
    gdiplus
    urlmon
    wininet
    winmm
    windowscodecs
    mfplat
    mfuuid
    ws2_32
)

set(COMMON_SOURCES
    src/ClassFactory.cpp
    src/ShellContextMenu.cpp
    src/VideoRenderer.cpp
    src/AudioRenderer.cpp
    src/UIOverlay.cpp
    src/PlayerEngine.cpp
    src/PreviewHandler.cpp
    src/ThumbnailProvider.cpp
    src/WicDecoder.cpp
    src/MftDecoder.cpp
    src/ShellNamespace.cpp
    src/SystemCodecs.cpp
    src/StarPlayer.rc
)

# 1. Shell Extension DLL with DelayLoad for FFmpeg dependencies
add_library(StarPlayerShellExt SHARED
    ${COMMON_SOURCES}
    src/DllMain.cpp
    src/StarPlayer.def
)
target_link_libraries(StarPlayerShellExt PRIVATE ${FFMPEG_LIBS} ${WIN_LIBS})
target_link_options(StarPlayerShellExt PRIVATE ${FFMPEG_DELAYLOAD_LIST})

# 2. Standalone Media Player Application
add_executable(StarPlayer WIN32
    ${COMMON_SOURCES}
    src/App/StarPlayerApp.cpp
    src/App/PotPlayerMenu.cpp
    src/App/TutorialDialog.cpp
    src/App/StoryboardDialog.cpp
    src/App/MediaInfoDialog.cpp
    src/App/QuickControlDialog.cpp
    src/App/FFmpegDownloader.cpp
    src/App/RealDownloaderDialog.cpp
    src/App/JumpTimeDialog.cpp
    src/App/ChapterListDialog.cpp
    src/App/VideoRecorder.cpp
    src/App/RadioBrowserDialog.cpp
    src/App/SubtitleSearchDialog.cpp
    src/App/SleepTimerDialog.cpp
    src/App/GifOptionsDialog.cpp
    src/App/BookmarkDialog.cpp
    src/App/AudioCdDialog.cpp
    src/App/EqEditorDialog.cpp
    src/App/CodecManagerDialog.cpp
    src/App/TaskbarIntegration.cpp
    src/App/TaskbarPlayerBar.cpp
    src/App/JplaySettingsDialog.cpp
    src/App/SvpControlDialog.cpp
    src/App/TrueTheaterDialog.cpp
    src/App/VlcEffectsDialog.cpp
    src/App/SmartLibraryDialog.cpp
    src/App/BatchTranscoderDialog.cpp
    src/App/RemoteControlServer.cpp
    src/App/SceneSearchDialog.cpp
    src/VisualizerPresets.cpp
    src/App/main_app.cpp
)
target_link_libraries(StarPlayer PRIVATE ${FFMPEG_LIBS} ${WIN_LIBS})
target_link_options(StarPlayer PRIVATE ${FFMPEG_DELAYLOAD_LIST})

# 3. Standalone Preview Test Harness Executable
add_executable(StarPlayerTest WIN32
    ${COMMON_SOURCES}
    src/TestHarness/main.cpp
)
target_link_libraries(StarPlayerTest PRIVATE ${FFMPEG_LIBS} ${WIN_LIBS})
target_link_options(StarPlayerTest PRIVATE ${FFMPEG_DELAYLOAD_LIST})

# 4. Standalone Windows GUI Setup Installer
add_executable(StarPlayerSetup WIN32
    src/Installer/StarPlayerSetup.cpp
    src/StarPlayer.rc
)
target_link_libraries(StarPlayerSetup PRIVATE ${WIN_LIBS})

file(GLOB FFMPEG_DLLS "${FFMPEG_ROOT}/bin/av*.dll" "${FFMPEG_ROOT}/bin/sw*.dll")

if(FFMPEG_DLLS)
    add_custom_command(TARGET StarPlayerShellExt POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} "$<TARGET_FILE_DIR:StarPlayerShellExt>"
    )

    add_custom_command(TARGET StarPlayer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} "$<TARGET_FILE_DIR:StarPlayer>"
    )

    add_custom_command(TARGET StarPlayerTest POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} "$<TARGET_FILE_DIR:StarPlayerTest>"
    )
endif()

