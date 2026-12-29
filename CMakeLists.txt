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
    if(MSVC)
        set(FFMPEG_DELAYLOAD_LIST "/DELAYLOAD:avformat-63.dll" "/DELAYLOAD:avcodec-63.dll" "/DELAYLOAD:avutil-61.dll" "/DELAYLOAD:swscale-10.dll" "/DELAYLOAD:swresample-7.dll")
    else()
        set(FFMPEG_DELAYLOAD_LIST "")
    endif()
    add_compile_definitions(STARPLAYER_X64)
else()
    set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/deps/ffmpeg_x86")
    if(MSVC)
        set(FFMPEG_DELAYLOAD_LIST "/DELAYLOAD:avformat-lav-63.dll" "/DELAYLOAD:avcodec-lav-63.dll" "/DELAYLOAD:avutil-lav-61.dll" "/DELAYLOAD:swscale-lav-10.dll" "/DELAYLOAD:swresample-lav-7.dll")
    else()
        set(FFMPEG_DELAYLOAD_LIST "")
    endif()
    add_compile_definitions(STARPLAYER_X86)
endif()

if(MINGW)
    add_compile_definitions(_WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A00000C)
    add_compile_options(-Wno-unknown-pragmas -fpermissive)
    add_link_options(-static-libgcc -static-libstdc++ -Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic)
endif()
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/deps/ffmpeg/include")
if(MINGW AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    link_directories("${FFMPEG_ROOT}/mingw_lib2")
else()
    link_directories("${FFMPEG_ROOT}/lib")
endif()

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
    propsys
    ksuser
    msimg32
    gdiplus
    urlmon
    wininet
    winmm
    windowscodecs
    mfplat
    mf
    mfreadwrite
    mfuuid
    ws2_32
)

set(COMMON_SOURCES
    src/ClassFactory.cpp
    src/ShellContextMenu.cpp
    src/VideoRenderer.cpp
    src/AudioRenderer.cpp
    src/FontSystem.cpp
    src/UIOverlay.cpp
    src/PlayerEngine.cpp
    src/PreviewHandler.cpp
    src/ThumbnailProvider.cpp
    src/WicDecoder.cpp
    src/WicEncoder.cpp
    src/WicMetadata.cpp
    src/WicSvgPdf.cpp
    src/Jbig2Decode.cpp
    src/WicFont.cpp
    src/MftHardware.cpp
    src/MfSink.cpp
    src/WicMetadataEmbed.cpp
    src/MftPerCodec.cpp
    src/MftDecoder.cpp
    src/MfMediaSource.cpp
    src/MftEncoder.cpp
    src/MfCompat.cpp
    src/ShellNamespace.cpp
    src/SystemCodecs.cpp
    src/SystemCodecs27.cpp
    src/StarPlayer.rc
)

add_library(StarCommon OBJECT ${COMMON_SOURCES})

# 1. Shell Extension DLL with DelayLoad for FFmpeg dependencies
add_library(StarPlayerShellExt SHARED
    $<TARGET_OBJECTS:StarCommon>
    src/DllMain.cpp
    src/StarPlayer.def
)
if(MINGW)
    set_target_properties(StarPlayerShellExt PROPERTIES PREFIX "")
endif()
target_link_libraries(StarPlayerShellExt PRIVATE ${FFMPEG_LIBS} ${WIN_LIBS})
target_link_options(StarPlayerShellExt PRIVATE ${FFMPEG_DELAYLOAD_LIST})

# 2. Standalone Media Player Application
add_executable(StarPlayer WIN32
    $<TARGET_OBJECTS:StarCommon>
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
    src/App/DarkThemeUI.cpp
    src/App/VideoMergerDialog.cpp
    src/App/RemoteControlServer.cpp
    src/App/SceneSearchDialog.cpp
    src/VisualizerPresets.cpp
    src/App/main_app.cpp
)
if(MINGW)
    target_link_options(StarPlayer PRIVATE -municode)
endif()
target_link_libraries(StarPlayer PRIVATE ${FFMPEG_LIBS} ${WIN_LIBS})
target_link_options(StarPlayer PRIVATE ${FFMPEG_DELAYLOAD_LIST})

# 3. Standalone Preview Test Harness Executable
add_executable(StarPlayerTest WIN32
    $<TARGET_OBJECTS:StarCommon>
    src/TestHarness/main.cpp
)
if(MINGW)
    target_link_options(StarPlayerTest PRIVATE -municode)
endif()
target_link_libraries(StarPlayerTest PRIVATE ${FFMPEG_LIBS} ${WIN_LIBS})
target_link_options(StarPlayerTest PRIVATE ${FFMPEG_DELAYLOAD_LIST})

# 3b. Codec round-trip test (console; Wine/real-Windows smoke)
add_executable(StarPlayerCodecTest
    tests/codec_test.cpp
    src/WicDecoder.cpp
    src/WicEncoder.cpp
    src/WicMetadata.cpp
    src/WicSvgPdf.cpp
    src/Jbig2Decode.cpp
    src/WicFont.cpp
    src/MftHardware.cpp
    src/MfSink.cpp
    src/WicMetadataEmbed.cpp
    src/MftPerCodec.cpp
    src/MftDecoder.cpp
    src/MftEncoder.cpp
    src/MfMediaSource.cpp
    src/MfCompat.cpp
)
target_link_libraries(StarPlayerCodecTest PRIVATE ${FFMPEG_LIBS} ${WIN_LIBS})
target_link_options(StarPlayerCodecTest PRIVATE ${FFMPEG_DELAYLOAD_LIST})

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


# 5. App-local Media Foundation shim pack (v2.8.0, for Windows N/LTSC/WinPE):
# mfplat.dll / mf.dll / mfreadwrite.dll implementing a common MF API subset
# over FFmpeg. Side-by-side beside an app ONLY -- never System32. The shim
# must not link the real mfplat/mf/mfreadwrite/mfuuid import libs.
set(MFSHIM_COMMON src/MfShim/mfshim_common.cpp src/MftPerCodec.cpp)
add_library(StarMfPlatShim SHARED src/MfShim/mfplat_shim.cpp ${MFSHIM_COMMON} src/MfShim/mfplat.def)
add_library(StarMfShim SHARED src/MfShim/mf_shim.cpp src/MfShim/mf_session.cpp src/MfShim/mf_evr.cpp src/MfShim/mf_capture.cpp ${MFSHIM_COMMON} src/MfShim/mf.def)
target_link_libraries(StarMfShim PRIVATE d3d11 dxgi user32 gdi32)
add_library(StarMfReadWriteShim SHARED src/MfShim/mfreadwrite_shim.cpp ${MFSHIM_COMMON} src/MfShim/mfreadwrite.def)
foreach(shim StarMfPlatShim StarMfShim StarMfReadWriteShim)
    target_compile_definitions(${shim} PRIVATE STAR_MFT_PERCODEC_NO_MFTREGISTER)
    target_link_libraries(${shim} PRIVATE ${FFMPEG_LIBS} ole32 oleaut32 advapi32 shlwapi ws2_32)
    if(MINGW)
        set_target_properties(${shim} PROPERTIES PREFIX "")
    endif()
endforeach()
if(MINGW)
    # Hardening (v3.2.0): force the real __cxa_pure_virtual into the shim
    # DLLs and their test. Without this it is a weak undefined symbol
    # (address 0), so any stray pure-virtual call -- e.g. the GCC
    # devirtualization of internal-linkage COM interfaces that crashed
    # -O2/-O3 builds before v3.2.0 -- jumps to 0 instead of aborting
    # with a diagnosable message. x86 mingw decorates it with a leading
    # underscore. The interface-linkage fix is the actual cure; this only
    # turns a future regression into an abort instead of a null jump.
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(STAR_PURE_VIRTUAL_SYM "__cxa_pure_virtual")
    else()
        set(STAR_PURE_VIRTUAL_SYM "___cxa_pure_virtual")
    endif()
    foreach(shim StarMfPlatShim StarMfShim StarMfReadWriteShim)
        target_link_options(${shim} PRIVATE "-Wl,-u,${STAR_PURE_VIRTUAL_SYM}")
    endforeach()
endif()
set_target_properties(StarMfPlatShim PROPERTIES OUTPUT_NAME "mfplat")
set_target_properties(StarMfShim PROPERTIES OUTPUT_NAME "mf")
set_target_properties(StarMfReadWriteShim PROPERTIES OUTPUT_NAME "mfreadwrite")

# Shim smoke test: links ONLY the shim import libs for MF APIs.
add_executable(StarMfShimTest src/MfShim/shim_test.cpp)
target_link_libraries(StarMfShimTest PRIVATE StarMfPlatShim StarMfShim StarMfReadWriteShim ole32 uuid)
if(MINGW)
    target_link_options(StarMfShimTest PRIVATE -municode "-Wl,-u,${STAR_PURE_VIRTUAL_SYM}")
endif()
