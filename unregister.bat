@echo off
:: StarPlayer Explorer Unregistration Script (Run as Administrator)
setlocal

set "DLL_PATH=%~dp0build\Release\StarPlayerShellExt.dll"

echo Unregistering StarPlayer Shell Extension...
regsvr32.exe /u /s "%DLL_PATH%"

echo Successfully unregistered StarPlayer from Windows Explorer.
pause
