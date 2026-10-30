call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cl.exe /I"C:\StarPlayer\deps\ffmpeg\include" /Fe:"C:\StarPlayer\StreamTest.exe" "C:\StarPlayer\StreamTest.cpp" /link /LIBPATH:"C:\StarPlayer\deps\ffmpeg\lib"
"C:\StarPlayer\StreamTest.exe"
