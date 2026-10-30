@echo off
setlocal enabledelayedexpansion

echo ========================================================
echo Building StarPlayer (Standalone FFmpeg Shell Extension)
echo ========================================================

set "VS_VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if exist "!VS_VCVARS!" (
    call "!VS_VCVARS!"
) else (
    echo Error: vcvars64.bat not found at !VS_VCVARS!
    exit /b 1
)

set "CMAKE_BIN=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "!CMAKE_BIN!" (
    set "CMAKE_BIN=cmake"
)

if not exist build mkdir build
cd build

echo Configuring CMake...
"!CMAKE_BIN!" .. -G "Visual Studio 17 2022" -A x64
if errorlevel 1 (
    echo CMake configure failed!
    exit /b 1
)

echo Building Release target...
"!CMAKE_BIN!" --build . --config Release
if errorlevel 1 (
    echo Build failed!
    exit /b 1
)

echo.
echo ========================================================
echo StarPlayer Build Succeeded!
echo Output directory: build\Release\
echo   - StarPlayerShellExt.dll (COM Shell Extension)
echo   - StarPlayerTest.exe     (Standalone Test Harness)
echo ========================================================
