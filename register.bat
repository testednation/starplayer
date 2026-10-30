@echo off
:: StarPlayer Explorer Registration Script (Run as Administrator)
setlocal

set "DLL_PATH=%~dp0build\Release\StarPlayerShellExt.dll"

if not exist "%DLL_PATH%" (
    echo Error: StarPlayerShellExt.dll not found at %DLL_PATH%
    echo Please run build.bat first!
    pause
    exit /b 1
)

echo Terminating running preview hosts...
taskkill /f /im prevhost.exe >nul 2>&1

echo Registering StarPlayer Shell Extension...
regsvr32.exe /s "%DLL_PATH%"

if %errorlevel% equ 0 (
    echo.
    echo ========================================================
    echo Successfully registered StarPlayer into Windows Explorer!
    echo Supported formats: .mp4, .mkv, .webm, .avi, .mov, .flv, .ts, .wmv, .m4v
    echo.
    echo Open File Explorer, select a media file, and press Alt+P to preview.
    echo ========================================================
) else (
    echo Registration failed. Please ensure you are running as Administrator.
)

pause
